#!/usr/bin/env python3
"""End-to-end QEMU tests for Standalone ThreadX OS on DM-5 & LS-100."""

from __future__ import annotations

import socket
import sys
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "emulator" / "control"))
from dm5_protocol import DM5Emulator  # noqa: E402


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def wait_for(chan, expect: str, timeout: float = 8.0) -> str:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        txt = chan.read_all()
        if expect in txt:
            return txt
        time.sleep(0.05)
    return chan.read_all()


def send_cmd(chan, cmd: str, expect: str, timeout: float = 5.0) -> str:
    before = len(chan.read_all())
    chan.send(cmd.rstrip("\r\n") + "\r")
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        txt = chan.read_all()[before:]
        if expect in txt:
            return txt
        time.sleep(0.05)
    return chan.read_all()[before:]


class ThreadXOSETETest(unittest.TestCase):
    def _launch(self, device: str, boot_mode: str = "sram", boot_key: str | None = "F1",
                with_usb: bool = False) -> DM5Emulator:
        build_dir = ROOT / "build" / f"os-{device}"
        fw = build_dir / ("t2020_firm_threadx.bin" if device == "dm5" else "t4018_firm_threadx.bin")
        emmc = build_dir / "emmc_threadx.img"
        self.assertTrue(fw.exists(), f"Missing {fw}")
        self.assertTrue(emmc.exists(), f"Missing {emmc}")
        machine = "olympus-dm5" if device == "dm5" else "olympus-ls100"
        emu = DM5Emulator(
            qmp_port=free_port(),
            uart_port=free_port(),
            ctl_port=free_port(),
            usb_cdc_port=free_port() if with_usb else None,
        )
        emu.launch(
            fw_path=fw,
            emmc_path=emmc,
            boot_mode=boot_mode,
            boot_key=boot_key,
            machine=machine,
            wait_ready_s=20.0,
        )
        return emu

    def test_dm5_dualboot_slot2_threadx_uart_vfp_lcd(self) -> None:
        emu = self._launch("dm5", boot_mode="sram", boot_key="F1", with_usb=False)
        try:
            boot_banner = wait_for(emu.uart, "Dual console ready", timeout=10.0)
            self.assertIn("ThreadX OS for Olympus DM-5", boot_banner)
            info_out = send_cmd(emu.uart, "info", "Olympus DM-5", timeout=5.0)
            self.assertIn("MMU=1", info_out)
            self.assertIn("VFP=1", info_out)

            ps_out = send_cmd(emu.uart, "ps", "shell", timeout=5.0)
            self.assertIn("usb", ps_out)
            self.assertIn("board", ps_out)
            self.assertIn("ui", ps_out)

            vfp_out = send_cmd(emu.uart, "vfp_test 2000", "PASS", timeout=8.0)
            self.assertIn("PASS", vfp_out)

            # Verify LCD console framebuffer is enabled and non-blank
            w, h, rgba, meta = emu.screen_raw()
            self.assertEqual((w, h), (240, 320))
            self.assertTrue(meta.get("enabled"))
            self.assertGreater(len(set(rgba[i:i+4] for i in range(0, len(rgba), 400))), 2)

            # Verify live key scanning via dm5-ctl
            emu.key_event("REC", True)
            time.sleep(0.05)
            keys_out = send_cmd(emu.uart, "keys", "REC", timeout=5.0)
            emu.key_event("REC", False)
            self.assertIn("REC", keys_out)

            # Verify DM-5 GIO 4 headphone (active-high) and GIO 6 extmic (active-low)
            self.assertIn("hp=OUT", keys_out)
            self.assertIn("mic=OUT", keys_out)
            emu.set_switch("headphone", True)
            emu.set_switch("extmic", True)
            time.sleep(0.05)
            jacks_in = send_cmd(emu.uart, "keys", "hp=IN", timeout=5.0)
            self.assertIn("hp=IN", jacks_in)
            self.assertIn("mic=IN", jacks_in)
            emu.set_switch("headphone", False)
            emu.set_switch("extmic", False)
        finally:
            emu.close(terminate=True)

    def test_ls100_dualboot_slot2_threadx_board_io(self) -> None:
        emu = self._launch("ls100", boot_mode="sram", boot_key="F1", with_usb=False)
        try:
            boot_banner = wait_for(emu.uart, "Dual console ready", timeout=10.0)
            self.assertIn("ThreadX OS for Olympus LS-100", boot_banner)
            info_out = send_cmd(emu.uart, "info", "176x220", timeout=5.0)
            self.assertIn("176x220", info_out)

            sbprc_out = send_cmd(emu.uart, "sbprc dump", "[0x55]", timeout=5.0)
            self.assertIn("[0x55] = 0xa0", sbprc_out.lower())

            w, h, rgba, meta = emu.screen_raw()
            self.assertEqual((w, h), (176, 220))
            self.assertTrue(meta.get("enabled"))
            self.assertGreater(len(set(rgba[i:i+4] for i in range(0, len(rgba), 400))), 2)

            # Verify LS-100 retains GIO 4 as HOLD switch
            emu.set_switch("hold", True)
            time.sleep(0.05)
            hold_out = send_cmd(emu.uart, "keys", "hold=ON", timeout=5.0)
            self.assertIn("hold=ON", hold_out)
            emu.set_switch("hold", False)
        finally:
            emu.close(terminate=True)

    def test_usb_cdc_enumeration_replay_and_shell_dm5(self) -> None:
        self._run_usb_cdc_test("dm5", "Olympus DM-5")

    def test_usb_cdc_enumeration_replay_and_shell_ls100(self) -> None:
        self._run_usb_cdc_test("ls100", "Olympus LS-100")

    def _run_usb_cdc_test(self, device: str, expected_name: str) -> None:
        emu = self._launch(device, boot_mode="sram", boot_key="F1", with_usb=True)
        try:
            assert emu.usb_cdc is not None
            # Wait for ThreadX boot on UART0 first
            boot = wait_for(emu.uart, "Dual console ready", timeout=10.0)
            self.assertIn(expected_name, boot)

            # Assert VBUS + DTR to trigger real TinyUSB enumeration & boot-log replay
            emu.set_usb(vbus=True, dtr=True)
            deadline = time.monotonic() + 8.0
            st = {}
            while time.monotonic() < deadline:
                st = emu.status()
                if st.get("usb_configured") and st.get("usb_dtr"):
                    break
                time.sleep(0.1)
            self.assertTrue(st.get("usb_configured"), f"USB failed to enumerate: {st}")
            self.assertEqual(st.get("usb_vid"), "0x1209")
            self.assertEqual(st.get("usb_pid"), "0x0001")
            self.assertEqual(st.get("usb_addr"), 1)

            # Confirm boot-log replay arrived over USB-CDC
            replay = wait_for(emu.usb_cdc, "End Replay", timeout=5.0)
            self.assertIn("Boot/Log Ring Replay", replay)
            self.assertIn(expected_name, replay)

            # Run interactive shell commands directly over USB-CDC
            usb_info = send_cmd(emu.usb_cdc, "usb status", "mounted=1", timeout=5.0)
            self.assertIn("vbus=1", usb_info)
            self.assertIn("dtr=1", usb_info)

            vfp_out = send_cmd(emu.usb_cdc, "vfp_test 1000", "PASS", timeout=8.0)
            self.assertIn("PASS", vfp_out)

            # Disconnect and reconnect VBUS, verifying clean re-enumeration
            emu.set_usb(vbus=False, dtr=False)
            time.sleep(0.3)
            emu.set_usb(vbus=True, dtr=True)
            deadline = time.monotonic() + 8.0
            while time.monotonic() < deadline:
                st = emu.status()
                if st.get("usb_configured") and st.get("usb_dtr"):
                    break
                time.sleep(0.1)
            self.assertTrue(st.get("usb_configured"), f"USB failed to re-enumerate: {st}")
            # UART0 must remain completely responsive
            uart_ok = send_cmd(emu.uart, "info", expected_name, timeout=5.0)
            self.assertIn(expected_name, uart_ok)
        finally:
            emu.close(terminate=True)


if __name__ == "__main__":
    unittest.main()
