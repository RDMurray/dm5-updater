#!/usr/bin/env python3
"""LS-100 QEMU boot tests. Skipped unless LS100_QEMU points at a
qemu-system-arm built with olympus_dm5.c and LS-100 firmware is present."""
import os, subprocess, sys, tempfile, unittest
from pathlib import Path
REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "emulator" / "tools"))
QEMU = os.environ.get("LS100_QEMU", "")
FW = REPO / "build/ls100/st1/t4018_firm.bin"

@unittest.skipUnless(QEMU and Path(QEMU).exists() and FW.exists(),
                     "LS100_QEMU / LS-100 firmware not available")
class TestLS100Boot(unittest.TestCase):
    def boot(self, fw, emmc, append="boot=sram"):
        with tempfile.TemporaryDirectory() as td:
            log = Path(td) / "uart.log"
            try:
                subprocess.run([QEMU, "-M", "olympus-ls100", "-accel", "tcg,tb-size=256",
                            "-display", "none", "-kernel", str(fw),
                            "-drive", f"file={emmc},if=none,id=emmc,format=raw",
                            "-append", append, "-serial", f"file:{log}",
                            "-serial", "null", "-monitor", "none"],
                               timeout=25, check=False)
            except subprocess.TimeoutExpired:
                pass  # firmware runs indefinitely; UART log is the evidence
            return log.read_bytes().decode(errors="replace")

    def test_stock_and_dualboot_slots(self):
        import build_dualboot_image as db, build_emmc_image as be
        # B:/system/omf is factory content the LS-100 update package does
        # not carry; without omf_config.bin OMX_Init fails. DM-5 st2 omf
        # files are the stand-in when available (DSP execution is HLE).
        omf_dir = next((p for p in (REPO / "build/v130/st2",
                                    REPO / "build/v151/st2")
                        if (p / "res250.bin").exists()), None)
        with tempfile.TemporaryDirectory() as td:
            td = Path(td)
            dual = td / "dual.bin"
            db.build_dualboot_firmware(FW, dual, device="ls100")
            emmc = td / "emmc.img"
            be.build_ls100_emmc_image(dual, emmc, user_sectors=65536,
                                      omf_dir=omf_dir)
            for append in ("boot=sram", "boot=sram bootkey=F1"):
                out = self.boot(dual, emmc, append)
                self.assertIn("Olympus Imaging build  110908-01", out)
                self.assertIn("GEAL START", out)
                if omf_dir is not None:
                    self.assertNotIn("OMX_Init failed", out)
                    self.assertNotIn("AudCtrlInitialize Failed", out)

if __name__ == "__main__":
    unittest.main()
