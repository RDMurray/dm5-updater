import ctypes as c
import errno
import io
import os
import tempfile
import unittest
from contextlib import contextmanager, redirect_stderr, redirect_stdout
from pathlib import Path
from unittest.mock import patch

import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import dm5_linux
import dm5_scsi
from dm5_update import main

WORKSPACE = Path(__file__).resolve().parents[2]
IMAGE_130 = WORKSPACE / "build/v130/st1/res251.bin"
IMAGE_151 = WORKSPACE / "build/v151/st1/res251.bin"

IDENTITY = ["12 00 00 00 ff 00", "e0 0b 00 04 00 00"]
PREFLIGHT = ["e0 02 00 12 00 00", "e0 00 00 08 00 00", "e0 01 08 00 00 00"]
CONDITIONAL = "e2 02 00 00 00 00"
PREPARE = "e4 00 00 00 00 00 00 00 00 00 00 00"
START = "e4 03 00 00 00 00 00 00 00 00 00 00"
READ = "28 08 00 00 00 08 00 00 01 00"
READ_WITHOUT_FUA = "28 00 00 00 00 08 00 00 01 00"
NOT_READY = bytes.fromhex("70 00 02 00 00 00 00 0a 00 00 00 00 04 00 00 00 00 00")
INVALID_FIELD = bytes.fromhex("70 00 05 00 00 00 00 0a 00 00 00 00 24 00 00 00 00 00")


class MountFixture(dm5_linux.Linux):
    def __init__(self, base):
        self.base = base
        super().__init__(proc=base / "proc", sys=base / "sys",
                         dev=base / "dev", lock_path=base / "lock")
        self.proc.mkdir()
        self.mountinfo = self.proc / "mountinfo"
        self.mountinfo.touch()
        (self.sys / "dev/block").mkdir(parents=True)

    def attach(self, name="recorder", *, minor=1, bus=1, lun=0, start=64,
               filesystem="vfat", pid="0240", usb_class="08", root="/"):
        usb = self.sys / "devices" / f"1-{bus}"
        interface = usb / f"1-{bus}:1.0"
        scsi = interface / f"{bus}:0:0:{lun}"
        sg = scsi / "scsi_generic" / f"sg{(bus - 1) * 4 + lun}"
        disk = scsi / "block" / f"sd{bus}{lun}"
        block = disk / f"{disk.name}{minor}"
        block.mkdir(parents=True)
        sg.mkdir(parents=True, exist_ok=True)
        (usb / "idVendor").write_text("07b4\n")
        (usb / "idProduct").write_text(pid + "\n")
        (interface / "bInterfaceClass").write_text(usb_class + "\n")
        (sg / "dev").write_text(f"21:{sg.name[2:]}\n")
        if not (disk / "device").is_symlink():
            (disk / "device").symlink_to(scsi)
            (disk / "queue").mkdir()
            (disk / "queue/logical_block_size").write_text("4096\n")
        (block / "partition").write_text(str(minor))
        (block / "start").write_text(str(start))
        (self.sys / "dev/block" / f"8:{minor}").symlink_to(block)
        point = self.base / name
        point.mkdir()
        encoded = str(point).replace(" ", r"\040")
        with self.mountinfo.open("a") as stream:
            stream.write(f"{200 + minor} 1 8:{minor} {root} {encoded} rw - {filesystem} /dev/dummy rw\n")
        return point

    def require_mount(self, mount, fd):
        path = Path(os.readlink(f"/proc/self/fd/{fd}"))
        visible = [m for m in self.mounts() if m.path == path or m.path in path.parents]
        self.assert_mount_id(max(visible, key=lambda m: len(m.path.parts)).id, mount.id)

    @staticmethod
    def assert_mount_id(actual, expected):
        if actual != expected:
            raise dm5_scsi.UpdateError("fixture mount changed")

    def detach(self, path):
        line = str(path).replace(" ", r"\040")
        lines = self.mountinfo.read_text().splitlines(keepends=True)
        self.mountinfo.write_text("".join(entry for entry in lines if entry.split()[4] != line))


class FakeSg(dm5_scsi.SgTransport):
    def __init__(self, test):
        self.test = test
        self.events = test.events
        self.active = set()
        self.next_fd = 100
        self.replies = {}
        self.prepare_attempted = False
        self.connected = True

    @contextmanager
    def open(self, volume, writable):
        fd = self.next_fd
        self.next_fd += 1
        self.active.add(fd)
        self.events.append(("open", fd, volume.sg_node.name, writable))
        try:
            yield fd
        finally:
            self.active.remove(fd)
            self.events.append(("close", fd))

    def ioctl(self, fd, request, arg):
        self.test.assertIn(fd, self.active)
        self.test.assertEqual(request, 0x2285)
        hdr = c.cast(arg, c.POINTER(dm5_scsi.SgIoHeader)).contents
        self.test.assertEqual(hdr.interface_id, ord("S"))
        self.test.assertEqual(hdr.flags, 0)
        cdb = c.string_at(hdr.cmdp, hdr.cmd_len).hex(" ")
        self.events.append(("scsi", fd, cdb, hdr.dxfer_direction, hdr.dxfer_len, hdr.timeout))
        if cdb == PREPARE:
            self.prepare_attempted = True
        overrides = self.replies.get(cdb, [])
        if overrides:
            reply = overrides.pop(0)
        elif cdb.startswith("28 ") and self.prepare_attempted:
            reply = {"sense": NOT_READY, "status": 2, "driver_status": 8, "info": 1, "data": b""}
        else:
            reply = {"data": {
                IDENTITY[0]: b"\x00" * 8 + b"OLYMPUS ",
                IDENTITY[1]: b"\x00\x00\x00\x15",
                PREFLIGHT[0]: bytes(18), PREFLIGHT[1]: bytes(8),
                PREFLIGHT[2]: b"\x03\x00\x03" + bytes(5),
                PREPARE: bytes(2),
            }.get(cdb, bytes(hdr.dxfer_len))}
        if isinstance(reply, int):
            c.set_errno(reply)
            return -1
        data = reply.get("data", b"")
        if data:
            c.memmove(hdr.dxferp, data, len(data))
        hdr.resid = hdr.dxfer_len - len(data)
        sense = reply.get("sense", b"")
        if sense:
            c.memmove(hdr.sbp, sense, len(sense))
        hdr.sb_len_wr = len(sense)
        for name in ("host_status", "status", "driver_status", "info"):
            setattr(hdr, name, reply.get(name, 0))
        return 0

    def require_connected(self, fd):
        self.test.assertIn(fd, self.active)
        if not self.connected:
            raise dm5_scsi.UpdateError("before E4 03: SCSI handle is no longer available")


@unittest.skipUnless(
    (Path(__file__).resolve().parents[2] / "build/v151/st1/res251.bin").exists()
    and (Path(__file__).resolve().parents[2] / "build/v130/st1/res251.bin").exists(),
    "DM-5 v1.51/v1.30 firmware assets not present "
    "(extract with emulator/tools/extract_firmware.py)")
class UpdaterTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.linux = MountFixture(Path(directory.name))
        self.events = []
        self.sg = FakeSg(self)
        self.unmount_error = None
        self.flush_error = None
        for target, replacement in (
            ("dm5_scsi.ioctl", self.sg.ioctl),
            ("dm5_linux.syncfs", self.flush),
            ("dm5_linux.umount2", self.unmount),
        ):
            patcher = patch(target, replacement)
            patcher.start()
            self.addCleanup(patcher.stop)

    def flush(self, fd):
        self.events.append(("flush", os.readlink(f"/proc/self/fd/{fd}")))
        if self.flush_error:
            c.set_errno(self.flush_error)
            return -1
        return 0

    def unmount(self, path, flags):
        self.assertEqual(flags, 0)
        path = os.fsdecode(path)
        self.events.append(("unmount", path))
        if self.unmount_error:
            c.set_errno(self.unmount_error)
            return -1
        self.linux.detach(path)
        return 0

    def run_cli(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            status = main(list(map(str, args)), linux=self.linux, transport=self.sg,
                          sleep=lambda delay: self.events.append(("sleep", delay)))
        return status, out.getvalue(), err.getvalue()

    def update(self, image=IMAGE_151, *args):
        return self.run_cli("update", "--firmware", image, *args)

    def scsi_commands(self):
        return [event[2] for event in self.events if event[0] == "scsi"]

    def assert_failed_before_start(self, result, message):
        self.assertEqual(result[0], 1, result)
        self.assertIn(message, result[2])
        self.assertNotIn(START, self.scsi_commands())

    def test_full_sequence(self):
        mount = self.linux.attach("DM 5", pid="0241")
        result = self.update()
        self.assertEqual(result[0], 0, result)
        self.assertIn("accepted E4 03 for firmware 1.51", result[1])
        self.assertEqual((mount / "System/Update/t2020_firm.bin").read_bytes(), IMAGE_151.read_bytes())
        self.assertEqual(self.events, [
            ("open", 100, "sg0", True),
            *[("scsi", 100, cdb, -3, 256, 2000) for cdb in IDENTITY + PREFLIGHT],
            ("scsi", 100, CONDITIONAL, -1, 0, 2000),
            ("flush", str(mount)),
            ("scsi", 100, READ, -3, 4096, 2000),
            ("unmount", str(mount)),
            ("sleep", 2.2), ("sleep", 0.2),
            ("scsi", 100, PREPARE, -3, 256, 2000),
            ("scsi", 100, READ, -3, 4096, 2000),
            ("sleep", 2),
            ("scsi", 100, START, -1, 0, 300000),
            ("sleep", 2), ("close", 100),
        ])

    def test_probe_is_read_only_and_ignores_subdirectory_binds(self):
        mount = self.linux.attach()
        self.linux.attach("subdirectory", minor=2, bus=2, root="/System")
        result = self.run_cli("probe")
        self.assertEqual(result[0], 0, result)
        self.assertIn(str(mount), result[1])
        self.assertEqual(self.scsi_commands(), IDENTITY)
        self.assertEqual(self.events[0], ("open", 100, "sg0", False))
        self.assertFalse((mount / "System").exists())
        self.assertFalse(self.linux.lock_path.exists())

    def test_conditional_uses_third_byte(self):
        self.linux.attach()
        self.sg.replies[PREFLIGHT[2]] = [{"data": b"\x03\x03\x00" + bytes(5)}]
        result = self.update(IMAGE_130)
        self.assertEqual(result[0], 0, result)
        self.assertIn("firmware 1.30", result[1])
        self.assertNotIn(CONDITIONAL, self.scsi_commands())

    def test_wrong_image_same_size(self):
        self.linux.attach()
        bad = self.linux.base / "wrong.bin"
        bad.write_bytes(bytes(IMAGE_130.stat().st_size))
        self.assert_failed_before_start(self.update(bad), "SHA-256")
        self.assertEqual(self.events, [])

    def test_wrong_usb_interface(self):
        self.linux.attach(usb_class="03")
        self.assert_failed_before_start(self.update(), "no matching")
        self.assertEqual(self.events, [])

    def test_wrong_inquiry_vendor(self):
        self.linux.attach()
        self.sg.replies[IDENTITY[0]] = [{"data": bytes(15)}]
        self.assert_failed_before_start(self.update(), "expected OLYMPUS")
        self.assertEqual(self.scsi_commands(), IDENTITY[:1])

    def test_wrong_model_endianness(self):
        self.linux.attach()
        self.sg.replies[IDENTITY[1]] = [{"data": b"\x15\x00\x00\x00"}]
        self.assert_failed_before_start(self.update(), "expected 00000015")
        self.assertEqual(self.scsi_commands(), IDENTITY)

    def test_short_model_response(self):
        self.linux.attach()
        self.sg.replies[IDENTITY[1]] = [{"data": bytes(3)}]
        self.assert_failed_before_start(self.update(), "short response")

    def test_short_preflight_response(self):
        mount = self.linux.attach()
        self.sg.replies[PREFLIGHT[2]] = [{"data": b"\x00\x03"}]
        self.assert_failed_before_start(self.update(), "E0 01 preflight: short response")
        self.assertNotIn(CONDITIONAL, self.scsi_commands())
        self.assertFalse((mount / "System").exists())

    def test_prepare_rejection_stops_before_readiness(self):
        self.linux.attach()
        self.sg.replies[PREPARE] = [{"status": 2}]
        self.assert_failed_before_start(self.update(), "E4 00 prepare")
        self.assertEqual(self.scsi_commands().count(READ), 1)

    def test_good_prepare_with_empty_payload_still_checks_readiness(self):
        self.linux.attach()
        self.sg.replies[PREPARE] = [{"data": b""}]
        result = self.update()
        self.assertEqual(result[0], 0, result)
        self.assertEqual(self.scsi_commands()[-3:], [PREPARE, READ, START])

    def test_staging_failure(self):
        mount = self.linux.attach()
        (mount / "System").touch()
        self.assert_failed_before_start(self.update(), "staging")
        self.assertNotIn(PREPARE, self.scsi_commands())

    def test_staged_hash_mismatch_preserves_existing_file(self):
        mount = self.linux.attach()
        directory = mount / "System/Update"
        directory.mkdir(parents=True)
        previous = directory / "t2020_firm.bin"
        previous.write_bytes(b"previous")
        real_fsync = os.fsync
        first_byte = IMAGE_151.read_bytes()[0] ^ 0xff

        def corrupt(fd):
            os.pwrite(fd, bytes([first_byte]), 0)
            real_fsync(fd)

        with patch("dm5_linux.os.fsync", corrupt):
            self.assert_failed_before_start(self.update(), "staged firmware size or SHA-256 mismatch")
        self.assertEqual(previous.read_bytes(), b"previous")
        self.assertEqual(list(directory.iterdir()), [previous])
        self.assertNotIn(PREPARE, self.scsi_commands())

    def test_flush_failure_never_falls_back(self):
        self.linux.attach()
        other = self.linux.attach("other", minor=2, start=128)
        self.flush_error = errno.EIO
        self.assert_failed_before_start(self.update(), "filesystem flush")
        self.assertFalse((other / "System").exists())
        self.assertNotIn(PREPARE, self.scsi_commands())

    def test_unmount_failure(self):
        self.linux.attach()
        self.unmount_error = errno.EBUSY
        self.assert_failed_before_start(self.update(), "unmount")
        self.assertNotIn(PREPARE, self.scsi_commands())

    def test_remount_before_trigger(self):
        mount = self.linux.attach()
        mountinfo = self.linux.mountinfo.read_text()
        original = self.sg.ioctl

        def remount_after_prepare(fd, request, arg):
            result = original(fd, request, arg)
            if self.scsi_commands()[-1] == PREPARE:
                self.linux.mountinfo.write_text(mountinfo)
            return result

        with patch("dm5_scsi.ioctl", remount_after_prepare):
            self.assert_failed_before_start(self.update(), f"mounted at {mount}")

    def test_short_baseline_read(self):
        self.linux.attach()
        self.sg.replies[READ] = [{"data": bytes(4095)}]
        self.assert_failed_before_start(self.update(), "baseline logical block read: short response")
        self.assertNotIn(PREPARE, self.scsi_commands())

    def test_readiness_reuses_raw_read_without_fua_when_recorder_rejects_fua(self):
        self.linux.attach()
        self.sg.replies[READ] = [{"status": 2, "sense": INVALID_FIELD, "driver_status": 8}]
        result = self.update()
        self.assertEqual(result[0], 0, result)
        self.assertEqual(self.scsi_commands()[-5:], [
            READ, READ_WITHOUT_FUA, PREPARE, READ_WITHOUT_FUA, START,
        ])

    def test_fua_rejection_after_prepare_never_changes_readiness_command(self):
        self.linux.attach()
        self.sg.replies[READ] = [
            {"data": bytes(4096)}, {"status": 2, "sense": INVALID_FIELD, "driver_status": 8},
        ]
        self.assert_failed_before_start(self.update(), "readiness after E4 00: ambiguous")
        self.assertNotIn(READ_WITHOUT_FUA, self.scsi_commands())

    def test_readiness_stays_readable(self):
        self.linux.attach()
        self.sg.replies[READ] = [{"data": bytes(4096)}] * 4
        self.assert_failed_before_start(self.update(), "volume still readable after three attempts")
        self.assertEqual(self.scsi_commands().count(READ), 4)

    def test_readiness_recorder_disappears(self):
        self.linux.attach()
        self.sg.replies[READ] = [{"data": bytes(4096)}, errno.ENODEV]
        self.assert_failed_before_start(self.update(), "readiness after E4 00")
        self.assertEqual(self.scsi_commands().count(READ), 2)

    def test_recorder_disappears_after_not_ready(self):
        self.linux.attach()
        self.sg.connected = False
        self.assert_failed_before_start(self.update(), "SCSI handle is no longer available")

    def test_readiness_rejects_deferred_sense(self):
        self.linux.attach()
        self.sg.replies[READ] = [
            {"data": bytes(4096)}, {"status": 2, "sense": b"\x71" + NOT_READY[1:]},
        ]
        self.assert_failed_before_start(self.update(), "ambiguous result")

    def test_readiness_accepts_descriptor_sense_on_third_poll(self):
        self.linux.attach()
        self.sg.replies[READ] = [{"data": bytes(4096)}] * 3 + [
            {"status": 2, "sense": bytes.fromhex("72 02 04 00 00 00 00 00"), "driver_status": 8},
        ]
        result = self.update()
        self.assertEqual(result[0], 0, result)
        self.assertEqual(self.scsi_commands().count(READ), 4)

    def test_151_prefers_lower_offset_across_luns_and_unmounts_all(self):
        high = self.linux.attach("high", minor=1, start=128)
        low = self.linux.attach("low", minor=2, start=64, lun=1)
        nonfat = self.linux.attach("nonfat", minor=3, filesystem="ext4")
        result = self.update()
        self.assertEqual(result[0], 0, result)
        self.assertFalse((high / "System").exists())
        self.assertTrue((low / "System/Update/t2020_firm.bin").exists())
        self.assertCountEqual([event[1] for event in self.events if event[0] == "unmount"],
                              list(map(str, (high, low, nonfat))))
        self.assertIn(("scsi", 101, START, -1, 0, 300000), self.events)

    def test_151_falls_back_only_on_staging_failure_same_lun(self):
        first = self.linux.attach()
        (first / "System").touch()
        other = self.linux.attach("other", minor=2, start=128)
        result = self.update()
        self.assertEqual(result[0], 0, result)
        self.assertIn("Trying the next volume", result[2])
        self.assertTrue((other / "System/Update/t2020_firm.bin").exists())
        self.assertEqual(self.scsi_commands().count(IDENTITY[0]), 1)
        self.assertEqual(self.scsi_commands().count(CONDITIONAL), 1)
        self.assertEqual(self.scsi_commands().count(START), 1)
        self.assertIn("28 08 00 00 00 10 00 00 01 00", self.scsi_commands())

    def test_preflight_error_does_not_fall_back(self):
        self.linux.attach()
        other = self.linux.attach("other", minor=2, start=128)
        self.sg.replies[CONDITIONAL] = [{"status": 2}]
        self.assert_failed_before_start(self.update(), "E2 02 conditional preflight")
        self.assertFalse((other / "System").exists())

    def test_130_uses_stable_device_order(self):
        low = self.linux.attach("low", minor=2, start=64)
        high = self.linux.attach("high", minor=1, start=128)
        result = self.update(IMAGE_130)
        self.assertEqual(result[0], 0, result)
        self.assertFalse((low / "System").exists())
        self.assertTrue((high / "System/Update/t2020_firm.bin").exists())

    def test_explicit_mount_picks_only_one_recorder_and_volume(self):
        first = self.linux.attach()
        other = self.linux.attach("other", minor=2, bus=2)
        result = self.update(IMAGE_151, "--mount", other)
        self.assertEqual(result[0], 0, result)
        self.assertFalse((first / "System").exists())
        self.assertTrue((other / "System/Update/t2020_firm.bin").exists())
        self.assertEqual(self.events[0], ("open", 100, "sg4", True))
        self.assertNotIn(("unmount", str(first)), self.events)

    def test_explicit_mount_disables_same_device_fallback(self):
        first = self.linux.attach()
        (first / "System").touch()
        other = self.linux.attach("other", minor=2, start=128)
        self.assert_failed_before_start(self.update(IMAGE_151, "--mount", first), "staging")
        self.assertFalse((other / "System").exists())

    def test_multiple_recorders_require_mount(self):
        self.linux.attach()
        self.linux.attach("other", minor=2, bus=2)
        self.assert_failed_before_start(self.update(), "multiple Olympus DM-5 recorders")
        self.assertEqual(self.scsi_commands(), IDENTITY * 2)

    def test_updater_lock_prevents_concurrent_run(self):
        self.linux.attach()
        with self.linux.lock():
            self.assert_failed_before_start(self.update(), "holds the updater lock")
        self.assertEqual(self.events, [])

    def test_start_accepts_tenth_attempt(self):
        self.linux.attach()
        self.sg.replies[START] = [errno.ENOMEM] * 9
        result = self.update()
        self.assertEqual(result[0], 0, result)
        self.assertEqual(self.scsi_commands().count(START), 10)
        self.assertEqual(self.events.count(("sleep", 0.01)), 9)

    def test_start_never_submits_an_eleventh_attempt(self):
        self.linux.attach()
        self.sg.replies[START] = [errno.EDOM] * 10
        result = self.update()
        self.assertEqual(result[0], 1, result)
        self.assertIn("ten attempts failed before submission", result[2])
        self.assertEqual(self.scsi_commands().count(START), 10)
        self.assertEqual(self.events.count(("sleep", 0.01)), 9)

    def test_start_device_rejection_is_terminal(self):
        self.linux.attach()
        self.sg.replies[START] = [{"status": 2, "sense": NOT_READY, "driver_status": 8}]
        result = self.update()
        self.assertEqual(result[0], 1, result)
        self.assertIn("rejected by recorder", result[2])
        self.assertEqual(self.scsi_commands().count(START), 1)

    def test_start_timeout_disconnect_and_interrupted_ioctl_are_uncertain(self):
        for reply in ({"host_status": 3}, errno.ENODEV, errno.EINTR):
            with self.subTest(reply=reply):
                self.events.clear()
                self.sg.prepare_attempted = False
                self.linux.attach(f"mount{self.sg.next_fd}", minor=self.sg.next_fd)
                self.sg.replies[START] = [reply]
                result = self.update()
                self.assertEqual(result[0], 2, result)
                self.assertIn("completion uncertain", result[2])
                self.assertEqual(self.scsi_commands().count(START), 1)

    def _make_custom_image(self, size=0x4000, stage1_b3=0xEB, sdram_vec=b"\x18\xf0\x9f\xe5"):
        buf = bytearray(size)
        buf[0:4] = bytes([0x77, 0x00, 0x00, stage1_b3])
        if size >= 0x1004:
            buf[0x1000:0x1004] = sdram_vec
        path = self.linux.base / f"custom_{size}_{stage1_b3}.bin"
        path.write_bytes(buf)
        return path

    def test_custom_image_rejected_without_flag(self):
        self.linux.attach()
        custom = self._make_custom_image()
        self.assert_failed_before_start(self.update(custom), "SHA-256")
        self.assertEqual(self.events, [])

    def test_custom_image_accepted_with_flag(self):
        mount = self.linux.attach("DM5", pid="0241")
        custom = self._make_custom_image(size=0x10000)
        result = self.update(custom, "--allow-custom-image", "--device", "dm5")
        self.assertEqual(result[0], 0, result)
        self.assertIn("WARNING: using custom unverified firmware image", result[2])
        self.assertIn("accepted E4 03 for firmware custom", result[1])
        self.assertEqual((mount / "System/Update/t2020_firm.bin").read_bytes(), custom.read_bytes())

    def test_custom_image_oversized_or_bad_headers_rejected(self):
        self.linux.attach()
        bad_stage1 = self._make_custom_image(stage1_b3=0x00)
        self.assert_failed_before_start(
            self.update(bad_stage1, "--allow-custom-image", "--device", "dm5"), "ARM Stage-1 branch"
        )
        bad_sdram = self._make_custom_image(sdram_vec=b"\x00\x00\x00\x00")
        self.assert_failed_before_start(
            self.update(bad_sdram, "--allow-custom-image", "--device", "dm5"), "ARM SDRAM reset vector"
        )
        too_small = self.linux.base / "small.bin"
        too_small.write_bytes(b"\x77\x00\x00\xeb" + b"\x00" * 512)
        self.assert_failed_before_start(
            self.update(too_small, "--allow-custom-image", "--device", "dm5"), "Partition 1 capacity"
        )


if __name__ == "__main__":
    unittest.main()
