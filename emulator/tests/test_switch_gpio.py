"""Check guest-visible switch levels with a paused Olympus QEMU (no firmware)."""

import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "control"))
from dm5_protocol import DM5Emulator  # noqa: E402

QEMU = os.environ.get("OLYMPUS_QEMU") or os.environ.get("LS100_QEMU")
GIO_I = 0xC0050010
GIO4 = 1 << 4
GIO6 = 1 << 6


@unittest.skipUnless(QEMU, "Set OLYMPUS_QEMU to the custom qemu-system-arm")
class SwitchGPIOTests(unittest.TestCase):
    def launch(self, machine):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        # The launcher requires a kernel file. No instructions execute under -S.
        image = Path(tmp.name) / "blank.bin"
        image.write_bytes(bytes(0x2000))
        self.emu = DM5Emulator(qmp_port=16444, uart_port=16445, ctl_port=16446)
        self.addCleanup(self.emu.close, terminate=True)
        self.emu.launch(image, machine=machine, start_paused=True, qemu_bin=QEMU)

    def assert_pins(self, expected):
        dump = self.emu.mem_read_hex(GIO_I, words=1)
        value = int(dump.split(":")[1].strip(), 16)
        self.assertEqual(value & (GIO4 | GIO6), expected, dump)

    def toggle(self, name, value, expected):
        reply = self.emu.set_switch(name, value)
        self.assertTrue(reply["ok"], reply)
        self.assertIs(self.emu.status()[name], value)
        self.assert_pins(expected)

    def reject(self, name, expected):
        reply = self.emu.set_switch(name, True)
        self.assertFalse(reply["ok"], reply)
        self.assertFalse(self.emu.status()[name])
        self.assert_pins(expected)

    def test_dm5_jacks(self):
        self.launch("olympus-dm5")
        self.assert_pins(GIO6)
        self.reject("hold", GIO6)
        self.toggle("headphone", True, GIO4 | GIO6)
        self.toggle("extmic", True, GIO4)
        self.toggle("headphone", False, 0)
        self.toggle("extmic", False, GIO6)

    def test_ls100_hold(self):
        self.launch("olympus-ls100")
        self.assert_pins(GIO4 | GIO6)
        self.toggle("hold", True, GIO6)
        self.reject("headphone", GIO6)
        self.reject("extmic", GIO6)
        self.toggle("hold", False, GIO4 | GIO6)
