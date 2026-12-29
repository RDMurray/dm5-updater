#!/usr/bin/env python3
"""LS-100 eMMC image builder tests (factory LBAs from REPORT-LS100-B)."""
import struct, sys, tempfile, unittest
from pathlib import Path
REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "emulator" / "tools"))
import build_emmc_image as be  # noqa: E402
FW = REPO_ROOT / "build/ls100/st1/t4018_firm.bin"

class TestLS100Emmc(unittest.TestCase):
    @unittest.skipUnless(FW.exists(), "LS-100 firmware not available")
    def test_layout(self):
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "emmc.img"
            info = be.build_ls100_emmc_image(FW, out, user_sectors=65536)
            data = out.read_bytes()
            self.assertEqual(data[510:512], b"\x55\xaa")
            parts = []
            for i in range(3):
                typ = data[446 + 16*i + 4]
                lba, secs = struct.unpack_from("<II", data, 446 + 16*i + 8)
                parts.append((typ, lba, secs))
            self.assertEqual(parts, [(0x06, 1, 130945), (0x06, 131295, 1048353),
                                     (0x0B, 1187840, 65536)])
            self.assertEqual(data[512:512+len(FW.read_bytes())], FW.read_bytes())
            self.assertEqual(info["part_b_lba"], 131295)
            self.assertEqual(info["omf_files"], [])

    @unittest.skipUnless(FW.exists(), "LS-100 firmware not available")
    def test_omf_dir_populates_b_system_omf(self):
        with tempfile.TemporaryDirectory() as td:
            td = Path(td)
            omf = td / "omf"
            omf.mkdir()
            (omf / "omf_config.bin").write_bytes(b"CFG!" * 100)
            (omf / "omf_dsp.em1").write_bytes(b"DSP!" * 100)
            (omf / "unrelated.txt").write_bytes(b"nope")
            out = td / "emmc.img"
            info = be.build_ls100_emmc_image(FW, out, user_sectors=65536,
                                             omf_dir=omf)
            self.assertEqual(info["omf_files"],
                             ["omf_config.bin", "omf_dsp.em1"])
            data = out.read_bytes()
            self.assertIn(b"CFG!" * 100, data)
            self.assertIn(b"DSP!" * 100, data)

if __name__ == "__main__":
    unittest.main()
