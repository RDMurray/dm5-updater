#!/usr/bin/env python3
"""LS-100 QEMU boot tests. Skipped unless LS100_QEMU points at a
qemu-system-arm built with olympus_dm5.c and LS-100 firmware is present."""
import os, re, subprocess, sys, tempfile, time, unittest
from pathlib import Path
REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "emulator" / "tools"))
sys.path.insert(0, str(REPO / "emulator" / "control"))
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

    def test_key_input_via_checker_key_state(self):
        """Injected matrix keys must clear the matching active-low bit in
        the firmware checker's `key state`, and RIGHT must move the
        Time & Date wizard field (framebuffer change)."""
        import build_emmc_image as be
        from dm5_protocol import DM5Emulator
        with tempfile.TemporaryDirectory() as td:
            emmc = Path(td) / "emmc.img"
            omf_dir = next((p for p in (REPO / "build/v130/st2",
                                        REPO / "build/v151/st2")
                            if (p / "res250.bin").exists()), None)
            be.build_ls100_emmc_image(FW, emmc, user_sectors=65536,
                                      omf_dir=omf_dir)
            emu = DM5Emulator(qmp_port=4744, uart_port=4745, ctl_port=4746)
            emu.launch(fw_path=FW, emmc_path=emmc, machine="olympus-ls100",
                       qemu_bin=QEMU, wait_ready_s=30.0)
            try:
                deadline = time.monotonic() + 90
                while "GblEvtSetActiveLCD" not in emu.uart.read_all():
                    self.assertLess(time.monotonic(), deadline)
                    time.sleep(0.25)
                time.sleep(5)
                emu.uart.exec_shell("add_key", wait_s=2.0)

                def key_state():
                    out = emu.uart.exec_shell("key state", wait_s=1.6)
                    m = re.search(r"key_state\s+'(\d+)", out)
                    self.assertIsNotNone(m, out)
                    return int(m.group(1))

                self.assertEqual(key_state(), 0xFFFFF)  # all released
                for name, bit in (("MENU", 12), ("UP", 4), ("BIT19", 19)):
                    self.assertTrue(emu.key_event(name, True)["ok"])
                    time.sleep(0.7)
                    self.assertEqual(key_state(), 0xFFFFF & ~(1 << bit), name)
                    self.assertTrue(emu.key_event(name, False)["ok"])
                    time.sleep(0.7)
                self.assertEqual(key_state(), 0xFFFFF)
                w, h, before, _ = emu.screen_raw()
                self.assertEqual((w, h), (176, 220))
                emu.key_tap("RIGHT", hold_ms=350)
                time.sleep(1.5)
                _, _, after, _ = emu.screen_raw()
                self.assertNotEqual(before, after)
            finally:
                emu.close(terminate=True)

if __name__ == "__main__":
    unittest.main()
