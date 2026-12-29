"""Mount discovery, staging and unmounting for the Linux updater."""

import ctypes as c
import fcntl
import hashlib
import os
import re
import secrets
import stat
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path

from dm5_scsi import UpdateError, libc

FAT_TYPES = {"vfat", "msdos", "fat"}
DIRECTORY = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW
FIRMWARE_NAME = "t2020_firm.bin"

syncfs = libc.syncfs
syncfs.argtypes = (c.c_int,)
syncfs.restype = c.c_int
umount2 = libc.umount2
umount2.argtypes = (c.c_char_p, c.c_int)
umount2.restype = c.c_int


class StagingError(UpdateError):
    """Copy or verification failed before the firmware file was published."""


@dataclass(frozen=True)
class Mount:
    id: int
    device: str
    root: str
    path: Path
    filesystem: str


@dataclass(frozen=True)
class Volume:
    mount: Mount
    usb: Path
    sg_node: Path
    sg_rdev: int
    start_bytes: int
    block_size: int

    @property
    def read_cdb(self):
        lba = self.start_bytes // self.block_size
        # FUA requests a read from the medium. SG_IO bypasses the host page cache.
        if lba <= 0xffffffff:
            return b"\x28\x08" + lba.to_bytes(4, "big") + b"\x00\x00\x01\x00"
        return b"\x88\x08" + lba.to_bytes(8, "big") + b"\x00\x00\x00\x01\x00\x00"


def unescape(field):
    return re.sub(r"\\([0-7]{3})", lambda match: chr(int(match[1], 8)), field)


def attribute(directory, name):
    return (directory / name).read_text(encoding="ascii").strip()


@contextmanager
def directory_fd(path, parent=None):
    fd = os.open(path, DIRECTORY, dir_fd=parent)
    try:
        yield fd
    finally:
        os.close(fd)


def check_call(result):
    if result != 0:
        code = c.get_errno()
        raise OSError(code, os.strerror(code))


class Linux:
    def __init__(self, proc=Path("/proc/self"), sys=Path("/sys"), dev=Path("/dev"),
                 lock_path=Path("/run/lock/dm5-update.lock")):
        self.proc = proc
        self.sys = sys
        self.dev = dev
        self.lock_path = lock_path

    @contextmanager
    def lock(self):
        fd = os.open(self.lock_path, os.O_WRONLY | os.O_CREAT | os.O_NOFOLLOW | os.O_NONBLOCK, 0o600)
        try:
            if not stat.S_ISREG(os.fstat(fd).st_mode):
                raise UpdateError("updater lock path is not a regular file")
            try:
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError as exc:
                raise UpdateError("another dm5-update run holds the updater lock") from exc
            yield
        finally:
            os.close(fd)

    def mounts(self):
        with (self.proc / "mountinfo").open(encoding="utf-8", errors="surrogateescape") as stream:
            for line in stream:
                left, right = line.split(" - ", 1)
                fields = left.split()
                yield Mount(int(fields[0]), fields[2], unescape(fields[3]),
                            Path(unescape(fields[4])), right.split()[0])

    def block_disk(self, mount):
        block = (self.sys / "dev" / "block" / mount.device).resolve(strict=True)
        disk = block.parent if (block / "partition").exists() else block
        return block, disk

    def usb_parent(self, disk):
        # Walk real sysfs device ancestry, never infer a USB parent from /dev names.
        storage = False
        for parent in disk.parents:
            if (parent / "bInterfaceClass").is_file():
                storage = attribute(parent, "bInterfaceClass").lower() == "08"
            if (parent / "idVendor").is_file():
                # Any Olympus (07b4) mass-storage PID: DM-5 is 0240/0241,
                # LS-100 PID is not yet known. The E0 0B DeviceID check in
                # Recorder.identify() is the real device gate.
                if (storage and attribute(parent, "idVendor").lower() == "07b4"):
                    return parent
                break
        return None

    def volume(self, mount):
        try:
            block, disk = self.block_disk(mount)
        except FileNotFoundError:
            return None
        usb = self.usb_parent(disk)
        if usb is None:
            return None
        scsi = (disk / "device").resolve(strict=True)
        sg_nodes = sorted((scsi / "scsi_generic").glob("sg[0-9]*"))
        if len(sg_nodes) != 1:
            raise UpdateError("expected one SCSI generic node for the LUN (check the sg module)")
        sg = sg_nodes[0]
        major, minor = map(int, attribute(sg, "dev").split(":"))
        block_size = int(attribute(disk / "queue", "logical_block_size"))
        start = 0 if block == disk else int(attribute(block, "start")) * 512
        if block_size <= 0 or start < 0 or start % block_size or start // block_size >= 2**64:
            raise UpdateError("invalid logical block size or partition starting offset")
        return Volume(mount, usb, self.dev / sg.name, os.makedev(major, minor), start, block_size)

    def require_mount(self, mount, fd):
        info = (self.proc / "fdinfo" / str(fd)).read_text()
        if f"mnt_id:\t{mount.id}\n" not in info:
            raise UpdateError(f"{mount.path}: mounted volume changed or is hidden")

    @contextmanager
    def staging_directory(self, mount, root_fd):
        try:
            os.mkdir("System", dir_fd=root_fd)
        except FileExistsError:
            pass
        with directory_fd("System", root_fd) as system:
            self.require_mount(mount, system)
            try:
                os.mkdir("Update", dir_fd=system)
            except FileExistsError:
                pass
            with directory_fd("Update", system) as update:
                self.require_mount(mount, update)
                yield update

    def stage(self, volume, firmware):
        mount = volume.mount
        published = False
        try:
            with directory_fd(mount.path) as root_fd:
                self.require_mount(mount, root_fd)
                with self.staging_directory(mount, root_fd) as update_fd:
                    self.stage_file(update_fd, firmware)
                    published = True
                try:
                    check_call(syncfs(root_fd))
                except OSError as exc:
                    raise UpdateError(f"filesystem flush at {mount.path}: {exc}") from exc
        except OSError as exc:
            if published:
                raise UpdateError(f"after publishing firmware at {mount.path}: {exc}") from exc
            raise StagingError(f"staging at {mount.path}: {exc}") from exc

    def stage_file(self, directory, firmware):
        temporary = f"dm5-{secrets.token_hex(8)}.tmp"
        fd = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600, dir_fd=directory)
        published = False
        try:
            with os.fdopen(fd, "wb") as stream:
                stream.write(firmware.data)
                stream.flush()
                try:
                    os.fsync(stream.fileno())
                except OSError as exc:
                    raise UpdateError(f"staged file flush: {exc}") from exc
            read_fd = os.open(temporary, os.O_RDONLY | os.O_NOFOLLOW, dir_fd=directory)
            with os.fdopen(read_fd, "rb") as stream:
                staged = stream.read(len(firmware.data) + 1)
            if len(staged) != len(firmware.data) or hashlib.sha256(staged).hexdigest() != firmware.digest:
                raise StagingError("staged firmware size or SHA-256 mismatch")
            os.replace(temporary, getattr(firmware, "filename", FIRMWARE_NAME), src_dir_fd=directory, dst_dir_fd=directory)
            published = True
        finally:
            if not published:
                try:
                    os.unlink(temporary, dir_fd=directory)
                except OSError as exc:
                    raise UpdateError(f"removing incomplete staged file {temporary}: {exc}") from exc

    def recorder_mounts(self, usb, known_devices):
        for mount in self.mounts():
            if mount.device in known_devices:
                yield mount
                continue
            try:
                _, disk = self.block_disk(mount)
                if self.usb_parent(disk) == usb:
                    yield mount
            except FileNotFoundError:
                continue

    def unmount(self, volume, known_devices):
        usb = volume.usb
        mounts = sorted(self.recorder_mounts(usb, known_devices),
                        key=lambda mount: (-len(mount.path.parts), mount.path))
        for mount in mounts:
            try:
                with directory_fd(mount.path) as fd:
                    self.require_mount(mount, fd)
                check_call(umount2(os.fsencode(mount.path), 0))
            except (OSError, UpdateError) as exc:
                raise UpdateError(f"unmount {mount.path}: {exc}") from exc
        self.require_unmounted(usb, known_devices)

    def require_unmounted(self, usb, known_devices):
        mounted = next(self.recorder_mounts(usb, known_devices), None)
        if mounted is not None:
            raise UpdateError(f"unmount check: recorder filesystem is mounted at {mounted.path}")
