#!/usr/bin/env python3
"""
Full-system QEMU E2E tests for the Olympus DM-5 dual-boot Stage-1 bootloader.

Runs in true `boot=sram` mode (SDRAM initially zeroed, SDHI1 pre-seeded to Boot ROM
handoff state, and strict CHG_PINSEL/CHG_PULL pinmux enforcement enabled):
  1. Default boot (no button held): Stage-1 loads Stock Slot 1 from eMMC LBA 9
     -> UART0 banner `110920-01`, System Info / SCSI version `Ver 1.510`.
  2. `F1` held at power-on (`bootkey=F1`): Stage-1 muxes GIO 85 / GIO 7, confirms
     2-phase active-low press, validates DM5B header & 32-bit checksum, loads Slot 2
     from LBA 32,770 -> UART0 banner `110920-02`, System Info / SCSI version `Ver 1.520`.
  3. Corrupted Slot 2 (`bootkey=F1` + 1 flipped byte in Slot 2 payload): Stage-1
     detects checksum mismatch and automatically falls back to Stock Slot 1 (`110920-01`).
  4. Empirical F1 soft-key check: pressing `F1` (bit 9, GIO 85 / GIO 7) on the live
     DM-5 Main Menu updates the LCD.
"""

from __future__ import annotations

import shutil
import struct
import sys
import tempfile
import time
import unittest
from pathlib import Path

from PIL import Image

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "emulator" / "control"))
sys.path.insert(0, str(REPO_ROOT / "emulator" / "tools"))

import build_dualboot_image as db  # noqa: E402
import build_emmc_image as emmc_builder  # noqa: E402
from dm5_protocol import DM5Emulator  # noqa: E402

FW_V151 = REPO_ROOT / "build/v151/st1/res251.bin"
ST2_DIR = REPO_ROOT / "build/v151/st2"


def _parse_xp_bytes(dump: str) -> bytes:
    """Parse QEMU QMP `xp /Nwx` output into little-endian bytes."""
    out = bytearray()
    for line in dump.splitlines():
        if ":" not in line:
            continue
        rhs = line.split(":", 1)[1].strip()
        for tok in rhs.split():
            if tok.startswith("0x"):
                out.extend(struct.pack("<I", int(tok, 16)))
    return bytes(out)


class TestDM5DualBootE2E(unittest.TestCase):
    qmp_port = 4744
    uart_port = 4745
    ctl_port = 4746

    @classmethod
    def setUpClass(cls):
        if not FW_V151.exists() or not ST2_DIR.exists():
            raise unittest.SkipTest("v1.51 firmware or st2 assets not available")
        cls._tmp = tempfile.TemporaryDirectory()
        td = Path(cls._tmp.name)
        cls.dualboot_fw = td / "t2020_firm_dualboot.bin"
        cls.emmc_img = td / "emmc_dualboot.img"
        db.build_dualboot_firmware(
            stock_fw_path=FW_V151,
            output_path=cls.dualboot_fw,
            trigger_key="F1",
            clone_version="1.52",
            clone_banner="110920-02",
        )
        emmc_builder.build_emmc_image(
            firmware_path=cls.dualboot_fw,
            st2_dir=ST2_DIR,
            output_path=cls.emmc_img,
            region="us",
            model="DM-5",
        )

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "_tmp"):
            cls._tmp.cleanup()

    def _boot_and_wait_banner(
        self,
        emmc_path: Path,
        boot_key: str | None = None,
        timeout_s: float = 35.0,
    ) -> tuple[DM5Emulator, str]:
        emu = DM5Emulator(
            qmp_port=self.qmp_port,
            uart_port=self.uart_port,
            ctl_port=self.ctl_port,
        )
        emu.launch(
            fw_path=self.dualboot_fw,
            emmc_path=emmc_path,
            boot_mode="sram",
            boot_key=boot_key,
            wait_ready_s=20.0,
        )
        deadline = time.monotonic() + timeout_s
        banner = ""
        while time.monotonic() < deadline:
            banner = emu.uart.read_all(clear=False)
            if "Olympus Imaging build" in banner:
                # Wait briefly for MMU + LCD bring-up
                st = emu.status()
                if st.get("mmu") and st.get("ticks", 0) > 200:
                    break
            time.sleep(0.25)
        return emu, banner

    def _read_sdram_ascii(self, emu: DM5Emulator, addr: int, nbytes: int = 12) -> bytes:
        words = (nbytes + 3) // 4
        dump = emu.mem_read_hex(addr, words=words)
        return _parse_xp_bytes(dump)[:nbytes]

    def test_01_default_boot_loads_stock_slot1_and_f1_key_works(self):
        emu, banner = self._boot_and_wait_banner(self.emmc_img, boot_key=None)
        try:
            self.assertIn("110920-01", banner, f"Expected stock Slot-1 banner, got: {banner!r}")
            self.assertNotIn("110920-02", banner)

            st = emu.status()
            self.assertTrue(st["mmu"])
            self.assertGreater(st["ticks"], 200)

            # Verify Slot-1 version strings in live SDRAM (System Info + USB SCSI E0 BE)
            self.assertEqual(self._read_sdram_ascii(emu, 0x3004F998, 9), b"Ver 1.510")
            self.assertEqual(self._read_sdram_ascii(emu, 0x301C4824, 9), b"Ver 1.510")

            # Wait past the "Please Wait" spinner and "Set Time & Date" splash
            # until the interactive Time & Date editor (nz ~3000) is on screen.
            # Spinner/splash frames are <1000 non-black pixels and ignore keys.
            def _non_black_pixels(rgba: bytes) -> int:
                return sum(1 for i in range(0, len(rgba), 4) if rgba[i] or rgba[i + 1] or rgba[i + 2])

            def _frame_diff(a: bytes, b: bytes) -> int:
                return sum(1 for x, y in zip(a, b) if x != y)

            def _wait_settled(timeout_s: float = 10.0, interval_s: float = 0.6) -> bytes:
                deadline = time.monotonic() + timeout_s
                _, _, prev, _ = emu.screen_raw()
                while time.monotonic() < deadline:
                    time.sleep(interval_s)
                    _, _, cur, _ = emu.screen_raw()
                    if _non_black_pixels(cur) > 500 and _frame_diff(prev, cur) == 0:
                        return cur
                    prev = cur
                return prev

            ui_deadline = time.monotonic() + 35.0
            st = {}
            clock_screen = b""
            while time.monotonic() < ui_deadline:
                st = emu.status()
                log = emu.uart.read_all(clear=False)
                if st.get("lcd_enabled") and "GEAL START" in log:
                    _, _, cur, _ = emu.screen_raw()
                    if _non_black_pixels(cur) > 2000:
                        clock_screen = cur
                        break
                time.sleep(0.4)
            self.assertTrue(st.get("lcd_enabled"), "Slot-1 OS must bring up LCD")
            self.assertGreater(
                _non_black_pixels(clock_screen), 2000,
                "Slot-1 OS must reach the interactive Time & Date editor",
            )

            # Confirm Time & Date with OK -> Voice Guide (On/Off, nz ~4993).
            emu.key_tap("OK", hold_ms=250)
            vg_deadline = time.monotonic() + 15.0
            vg_screen = b""
            while time.monotonic() < vg_deadline:
                time.sleep(0.4)
                _, _, cur, _ = emu.screen_raw()
                if _non_black_pixels(cur) > 4000:
                    vg_screen = cur
                    break
            self.assertGreater(
                _non_black_pixels(vg_screen), 4000,
                "OK on Time & Date must reach the Voice Guide selector",
            )
            _wait_settled(timeout_s=6.0)

            # Confirm Voice Guide with OK -> Main Menu.
            emu.key_tap("OK", hold_ms=250)
            menu_deadline = time.monotonic() + 15.0
            while time.monotonic() < menu_deadline:
                time.sleep(0.4)
                _, _, cur, _ = emu.screen_raw()
                if _non_black_pixels(cur) > 500 and _frame_diff(vg_screen, cur) > 2000:
                    break
            b1 = _wait_settled(timeout_s=10.0)

            # Pressing F1 on Main Menu must visibly change the LCD.
            emu.key_tap("F1", hold_ms=250)
            diff = 0
            f1_deadline = time.monotonic() + 10.0
            while time.monotonic() < f1_deadline:
                time.sleep(0.5)
                _, _, b2, _ = emu.screen_raw()
                diff = _frame_diff(b1, b2)
                if diff > 5000:
                    break
            self.assertGreater(
                diff, 5000,
                "Pressing F1 (bit 9, GIO 85/GIO 7) on Main Menu must visibly change the LCD",
            )
        finally:
            emu.close(terminate=True)

    def test_02_f1_held_at_boot_loads_slot2_v152(self):
        emu, banner = self._boot_and_wait_banner(self.emmc_img, boot_key="F1")
        try:
            # Release F1 after Stage-1 hands off to Slot-2 OS
            emu.key_event("F1", False)
            self.assertIn("110920-02", banner, f"Expected Slot-2 banner 110920-02, got: {banner!r}")
            self.assertNotIn("110920-01", banner)

            st = emu.status()
            self.assertTrue(st["mmu"])
            self.assertGreater(st["ticks"], 200)

            # Verify Slot-2 version strings in live SDRAM (System Info, Service Info, USB SCSI E0 BE)
            self.assertEqual(self._read_sdram_ascii(emu, 0x3004F998, 9), b"Ver 1.520")
            self.assertEqual(self._read_sdram_ascii(emu, 0x30073E48, 9), b"Ver 1.520")
            self.assertEqual(self._read_sdram_ascii(emu, 0x301C4824, 9), b"Ver 1.520")

            # Wait for full GEAL UI + USRAPP/TTSCNT bring-up in Slot 2
            ui_deadline = time.monotonic() + 25.0
            while time.monotonic() < ui_deadline:
                st = emu.status()
                log = emu.uart.read_all(clear=False)
                if st.get("lcd_enabled") and "GEAL START" in log:
                    break
                time.sleep(0.3)
            self.assertTrue(st["lcd_enabled"], "Slot-2 OS must bring up LCD")
            time.sleep(1.5)

            # Confirm live uITRON shell responds normally in Slot 2 with full tasks running
            sh = emu.uart.exec_shell("tsk", wait_s=1.5)
            self.assertIn("USRAPP", sh)
            self.assertIn("KEYCNT", sh)
            self.assertIn("TTSCNT", sh)
        finally:
            emu.close(terminate=True)

    def test_03_corrupted_slot2_falls_back_to_stock_slot1(self):
        with tempfile.TemporaryDirectory() as td:
            corrupt_emmc = Path(td) / "emmc_corrupt_slot2.img"
            shutil.copyfile(self.emmc_img, corrupt_emmc)
            # Flip 1 byte inside Slot-2 payload (eMMC LBA 32,770 + 64 bytes)
            flip_off = db.SLOT2_PAYLOAD_LBA * 512 + 64
            with open(corrupt_emmc, "r+b") as fp:
                fp.seek(flip_off)
                b0 = fp.read(1)
                fp.seek(flip_off)
                fp.write(bytes([b0[0] ^ 0xFF]))

            emu, banner = self._boot_and_wait_banner(corrupt_emmc, boot_key="F1")
            try:
                emu.key_event("F1", False)
                self.assertIn(
                    "110920-01",
                    banner,
                    f"Corrupted Slot 2 must fall back to Stock Slot 1 (110920-01), got: {banner!r}",
                )
                self.assertEqual(self._read_sdram_ascii(emu, 0x3004F998, 9), b"Ver 1.510")
            finally:
                emu.close(terminate=True)


if __name__ == "__main__":
    unittest.main()
