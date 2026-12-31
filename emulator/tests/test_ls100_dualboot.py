#!/usr/bin/env python3
"""Unit tests for LS-100 dual-boot builder support (REPORT-LS100-A/B constants)."""

from __future__ import annotations

import hashlib
import struct
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "emulator" / "tools"))

import build_dualboot_image as db  # noqa: E402

FW_LS100 = REPO_ROOT / "build/ls100/st1/t4018_firm.bin"


class TestLS100DualBoot(unittest.TestCase):
    def test_stub_fits_600_byte_tail_all_keys(self):
        dev = db.DEVICES["ls100"]
        max_space = dev["stub_end_addr"] - dev["stub_patch_addr"]
        self.assertEqual(max_space, 600)
        for key in db.LS100_KEY_MATRIX:
            for default_slot in (1, 2):
                code = db.build_stage1_dualboot_stub(
                    trigger_key=key, default_slot=default_slot, device="ls100")
                self.assertEqual(len(code) % 4, 0)
                self.assertLessEqual(len(code), max_space, key)

    def test_ls1b_header_entry_and_checksum(self):
        payload = b"\x01\x02\x03\x04" * 100
        hdr = db.build_dm5b_header(payload, entry_addr=0x300000CC,
                                   magic=db.DEVICES["ls100"]["magic"])
        magic, size, load, entry, cksum, flags = struct.unpack_from("<6I", hdr, 0)
        self.assertEqual(magic, 0x4231534C)  # "LS1B"
        self.assertEqual((size, load, entry), (len(payload), 0x30000000, 0x300000CC))
        self.assertEqual(cksum, db.word_checksum32(payload))

    def test_dm5_stub_unchanged_shape(self):
        # DM5 defaults must keep historical size/tail.
        self.assertEqual(len(db.build_stage1_dualboot_stub()), 456)
        self.assertEqual(db.STUB_END_ADDR - db.STUB_PATCH_ADDR, 596)

    @unittest.skipUnless(FW_LS100.exists(), "LS-100 v1.40 firmware not available")
    def test_build_ls100_dualboot_clone(self):
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "t4018_firm_dualboot.bin"
            info = db.build_dualboot_firmware(FW_LS100, out, device="ls100")
            self.assertEqual(info["total_bytes"], 33211916)
            self.assertEqual(info["slot2_hdr_lba"], 32769)
            self.assertEqual(info["slot2_entry_addr"], "0x300000cc")
            data = out.read_bytes()
            # Hook patched to branch into stub tail; stub present at 0xDA8.
            hook = struct.unpack_from("<I", data, 0xD60)[0]
            self.assertEqual(hook & 0xFF000000, 0xEA000000)
            self.assertTrue(any(data[0xDA8:0x1000]))
            # Slot-2 header + clone payload identical to stock main image.
            hdr = data[db.SLOT2_OFFSET:db.SLOT2_OFFSET + 512]
            magic, size, load, entry, cksum, _ = struct.unpack_from("<6I", hdr, 0)
            self.assertEqual(magic, 0x4231534C)
            payload = data[db.SLOT2_OFFSET + 512:]
            stock = FW_LS100.read_bytes()
            self.assertEqual(payload, stock[0x1000:])
            self.assertEqual(cksum, db.word_checksum32(payload))
            self.assertEqual(info["sha256"], hashlib.sha256(data).hexdigest())

    @unittest.skipUnless(FW_LS100.exists(), "LS-100 v1.40 firmware not available")
    def test_ls100_explicit_entry_addr_preserved(self):
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "t4018_firm_dualboot.bin"
            info = db.build_dualboot_firmware(
                FW_LS100, out, device="ls100", entry_addr=0x30000000)
            self.assertEqual(info["slot2_entry_addr"], "0x30000000")
            hdr = out.read_bytes()[db.SLOT2_OFFSET:db.SLOT2_OFFSET + 512]
            entry = struct.unpack_from("<I", hdr, 12)[0]
            self.assertEqual(entry, 0x30000000)


if __name__ == "__main__":
    unittest.main()
