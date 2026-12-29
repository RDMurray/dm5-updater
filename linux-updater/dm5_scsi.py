"""Linux SCSI generic transport and the DM-5 command sequence."""

import ctypes as c
import errno
import os
import select
import stat
from contextlib import contextmanager
from dataclasses import dataclass

SG_IO = 0x2285
SG_DXFER_NONE = -1
SG_DXFER_FROM_DEV = -3

INQUIRY = bytes.fromhex("12 00 00 00 ff 00")
MODEL_ID = bytes.fromhex("e0 0b 00 04 00 00")
PREFLIGHT_02 = bytes.fromhex("e0 02 00 12 00 00")
PREFLIGHT_00 = bytes.fromhex("e0 00 00 08 00 00")
PREFLIGHT_01 = bytes.fromhex("e0 01 08 00 00 00")
CONDITIONAL = bytes.fromhex("e2 02 00 00 00 00")
PREPARE = bytes.fromhex("e4 00") + bytes(10)
START = bytes.fromhex("e4 03") + bytes(10)


class UpdateError(Exception):
    pass


class UncertainCompletion(UpdateError):
    pass


class BeforeSubmission(OSError):
    """The sg driver rejected the request before queuing it."""


libc = c.CDLL(None, use_errno=True)
ioctl = libc.ioctl
ioctl.argtypes = (c.c_int, c.c_ulong, c.c_void_p)
ioctl.restype = c.c_int


class SgIoHeader(c.Structure):
    # Native layout of sg_io_hdr_t from <scsi/sg.h>.
    _fields_ = [
        ("interface_id", c.c_int),
        ("dxfer_direction", c.c_int),
        ("cmd_len", c.c_ubyte),
        ("mx_sb_len", c.c_ubyte),
        ("iovec_count", c.c_ushort),
        ("dxfer_len", c.c_uint),
        ("dxferp", c.c_void_p),
        ("cmdp", c.c_void_p),
        ("sbp", c.c_void_p),
        ("timeout", c.c_uint),
        ("flags", c.c_uint),
        ("pack_id", c.c_int),
        ("usr_ptr", c.c_void_p),
        ("status", c.c_ubyte),
        ("masked_status", c.c_ubyte),
        ("msg_status", c.c_ubyte),
        ("sb_len_wr", c.c_ubyte),
        ("host_status", c.c_ushort),
        ("driver_status", c.c_ushort),
        ("resid", c.c_int),
        ("duration", c.c_uint),
        ("info", c.c_uint),
    ]


@dataclass(frozen=True)
class Response:
    data: bytes
    sense: bytes
    status: int
    host: int
    driver: int
    info: int
    residual_valid: bool

    @property
    def good(self):
        return (
            self.status == self.host == self.driver == 0
            and not self.info & 1
            and self.residual_valid
        )

    @property
    def device_status(self):
        return (
            self.host == 0
            and self.status != 0
            and (self.driver == 0 or (self.status == 2 and self.driver == 8))
        )

    @property
    def current_sense(self):
        if not (self.device_status and self.status == 2 and self.residual_valid):
            return None
        sense = self.sense
        if len(sense) < 8 or len(sense) < 8 + sense[7]:
            return None
        if sense[0] & 0x7f == 0x70 and sense[7] >= 6:
            return sense[2] & 0x0f, sense[12], sense[13]
        if sense[0] == 0x72:
            return sense[1] & 0x0f, sense[2], sense[3]
        return None

    def describe(self):
        host = {1: "no connection", 3: "timeout", 4: "bad target"}.get(self.host)
        status = f"SCSI status={self.status:#04x}, host={self.host:#04x}"
        if host:
            status += f" ({host})"
        status += f", driver={self.driver:#04x}, info={self.info:#x}"
        if self.sense:
            status += f", sense={self.sense.hex(' ')}"
        if not self.residual_valid:
            status += ", invalid residual count"
        return status


class SgTransport:
    @contextmanager
    def open(self, volume, writable):
        mode = os.O_RDWR if writable else os.O_RDONLY
        fd = os.open(volume.sg_node, mode | os.O_NONBLOCK | os.O_NOFOLLOW)
        try:
            node = os.fstat(fd)
            if not stat.S_ISCHR(node.st_mode) or node.st_rdev != volume.sg_rdev:
                raise UpdateError(f"{volume.sg_node} no longer matches sysfs")
            yield fd
        finally:
            os.close(fd)

    def require_connected(self, fd):
        poller = select.poll()
        poller.register(fd, 0)
        if poller.poll(0):
            raise UpdateError("before E4 03: SCSI handle is no longer available")

    def send(self, fd, command, direction, size, timeout):
        cdb = c.create_string_buffer(command, len(command))
        data = c.create_string_buffer(size) if size else None
        sense = c.create_string_buffer(252)
        hdr = SgIoHeader(
            interface_id=ord("S"),
            dxfer_direction=direction,
            cmd_len=len(command),
            mx_sb_len=len(sense),
            dxfer_len=size,
            dxferp=c.addressof(data) if data is not None else None,
            cmdp=c.addressof(cdb),
            sbp=c.addressof(sense),
            timeout=timeout,
        )
        # Call libc directly so an interrupted ioctl is never silently repeated.
        if ioctl(fd, SG_IO, c.byref(hdr)) < 0:
            code = c.get_errno()
            # sg queue exhaustion and allocation errors precede submission.
            error = BeforeSubmission if code in (errno.EDOM, errno.ENOMEM, errno.EAGAIN) else OSError
            raise error(code, os.strerror(code))
        valid = 0 <= hdr.resid <= size
        payload = bytes(data)[:size - hdr.resid] if data is not None and valid else b""
        return Response(payload, bytes(sense)[:hdr.sb_len_wr], hdr.status,
                        hdr.host_status, hdr.driver_status, hdr.info, valid)


class Recorder:
    def __init__(self, transport, handle):
        self.transport = transport
        self.handle = handle

    def send(self, cdb, size, timeout=2000):
        direction = SG_DXFER_FROM_DEV if size else SG_DXFER_NONE
        return self.transport.send(self.handle, cdb, direction, size, timeout)

    def require_good(self, step, cdb, size, minimum=0):
        try:
            response = self.send(cdb, size)
        except OSError as exc:
            raise UpdateError(f"{step}: {exc}") from exc
        if not response.good:
            raise UpdateError(f"{step}: {response.describe()}")
        if len(response.data) < minimum:
            raise UpdateError(f"{step}: short response ({len(response.data)} of {minimum} required bytes)")
        return response.data

    def identify(self, expected_id=None):
        """Return E0 0B DeviceID (DM-5=21, LS-100=29); optionally enforce it."""
        inquiry = self.require_good("INQUIRY", INQUIRY, 256, 15)
        if inquiry[8:15] != b"OLYMPUS":
            raise UpdateError("INQUIRY: expected OLYMPUS vendor")
        model = self.require_good("E0 0B model ID", MODEL_ID, 256, 4)
        device_id = int.from_bytes(model[:4], "big")
        if expected_id is not None and device_id != expected_id:
            raise UpdateError(
                f"E0 0B model ID: expected {expected_id:08x}, got {model[:4].hex()}")
        self.device_id = device_id
        return device_id

    def preflight(self):
        self.require_good("E0 02 preflight", PREFLIGHT_02, 256, 18)
        self.require_good("E0 00 preflight", PREFLIGHT_00, 256, 8)
        data = self.require_good("E0 01 preflight", PREFLIGHT_01, 256, 3)
        if data[2] == 3:
            self.require_good("E2 02 conditional preflight", CONDITIONAL, 0)

    def baseline_read(self, cdb, size):
        try:
            response = self.send(cdb, size)
        except OSError as exc:
            raise UpdateError(f"baseline logical block read: {exc}") from exc
        if response.current_sense == (5, 0x24, 0):
            # The tested DM-5 rejected FUA. Keep the read on SG_IO and require a
            # successful baseline with the exact CDB used after E4 00.
            cdb = cdb[:1] + b"\0" + cdb[2:]
            self.require_good("baseline logical block read without FUA", cdb, size, size)
        elif not response.good:
            raise UpdateError(f"baseline logical block read: {response.describe()}")
        elif len(response.data) != size:
            raise UpdateError("baseline logical block read: short response")
        return cdb

    def wait_for_not_ready(self, cdb, size):
        for _ in range(3):
            try:
                response = self.send(cdb, size)
            except OSError as exc:
                raise UpdateError(f"readiness after E4 00: {exc}") from exc
            sense = response.current_sense
            if sense is not None and sense[0] == 2:
                return
            if not response.good:
                raise UpdateError(f"readiness after E4 00: ambiguous result ({response.describe()})")
            if len(response.data) != size:
                raise UpdateError("readiness after E4 00: short logical block read")
        raise UpdateError("readiness after E4 00: volume still readable after three attempts")

    def start(self, sleep):
        for attempt in range(1, 11):
            self.transport.require_connected(self.handle)
            try:
                response = self.send(START, 0, 300000)
            except BeforeSubmission as exc:
                if attempt == 10:
                    raise UpdateError(f"E4 03: ten attempts failed before submission ({exc})") from exc
                sleep(0.01)
                continue
            except (OSError, KeyboardInterrupt) as exc:
                detail = str(exc) or "interrupted while awaiting status"
                raise UncertainCompletion(f"E4 03 completion uncertain: {detail}") from exc
            if response.good:
                return
            if response.device_status:
                raise UpdateError(f"E4 03 rejected by recorder: {response.describe()}")
            raise UncertainCompletion(f"E4 03 completion uncertain: {response.describe()}")
