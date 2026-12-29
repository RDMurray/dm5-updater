"""LS-100 support in the shared linux updater (mocked SCSI, no hardware)."""
import sys, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import dm5_update as u
from dm5_scsi import Recorder, Response, UpdateError

class FakeTransport:
    def __init__(self, device_id): self.device_id = device_id
    def send(self, fd, cdb, direction, size, timeout):
        if cdb[0] == 0x12:
            data = b"\x00" * 8 + b"OLYMPUS" + b"\x00" * 241
        else:
            data = self.device_id.to_bytes(4, "big") + b"\x00" * 252
        return Response(data[:size], b"", 0, 0, 0, 0, True)

class TestLS100Updater(unittest.TestCase):
    def test_identify_ls100_and_dm5(self):
        self.assertEqual(Recorder(FakeTransport(29), 0).identify(), 29)
        self.assertEqual(Recorder(FakeTransport(21), 0).identify(), 21)
        with self.assertRaises(UpdateError):
            Recorder(FakeTransport(29), 0).identify(expected_id=21)

    def test_profiles(self):
        self.assertEqual(u.DEVICES["ls100"]["filename"], "t4018_firm.bin")
        self.assertEqual(u.DEVICES["ls100"]["part1_max_bytes"], 67043840)
        self.assertEqual(u.DEVICE_BY_ID[29], "ls100")

    def test_custom_cap_ls100(self):
        data = bytearray(0x2000); data[3] = 0xEB
        data[0x1000:0x1004] = u.SDRAM_RESET_VECTOR
        u.validate_custom_firmware(bytes(data), device="ls100")
        with self.assertRaises(UpdateError):
            u.validate_custom_firmware(b"\x00" * (67043840 + 1), device="ls100")

    def test_device_mismatch_refused(self):
        fw = u.Firmware("1.40", "x", b"", device="ls100")
        rec = Recorder(FakeTransport(21), 0); rec.device = "dm5"
        class V:  # minimal volume stand-in
            class mount: path = Path("/mnt/x")
        with self.assertRaises(UpdateError):
            u.update(None, [(V(), rec)], fw, lambda s: None)

if __name__ == "__main__":
    unittest.main()
