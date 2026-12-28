#!/usr/bin/env python3
"""Unit tests for the Olympus DM-5 dual-boot Stage-1 patcher and image builder."""

from __future__ import annotations

import struct
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "emulator" / "tools"))

import build_dualboot_image as db  # noqa: E402

FW_V151 = REPO_ROOT / "agent-trees/run-DM5-F/downloads/v151_extracted/st1_extracted/res251.bin"


class TestDualBootImageBuilder(unittest.TestCase):
    def test_stage1_stub_fits_in_free_tail_for_all_keys(self):
        max_space = db.STUB_END_ADDR - db.STUB_PATCH_ADDR
        self.assertEqual(max_space, 596)
        for key in db.KEY_MATRIX:
            code = db.build_stage1_dualboot_stub(trigger_key=key)
            self.assertEqual(len(code) % 4, 0)
            self.assertGreater(len(code), 120)
            self.assertLessEqual(len(code), max_space, f"Stub for {key} exceeded 596-byte tail")

    def test_word_checksum32_and_dm5b_header(self):
        payload = b"\x01\x02\x03\x04\x10\x20\x30\x40\xAA"
        # Word 0 = 0x04030201, Word 1 = 0x40302010, Word 2 = 0x000000AA
        expected = (0x04030201 + 0x40302010 + 0x000000AA) & 0xFFFFFFFF
        self.assertEqual(db.word_checksum32(payload), expected)
        hdr = db.build_dm5b_header(payload, load_addr=0x30000000, entry_addr=0x300000E0)
        self.assertEqual(len(hdr), 512)
        magic, size, load_addr, entry_addr, cksum, flags = struct.unpack_from("<6I", hdr, 0)
        self.assertEqual(magic, db.DM5B_MAGIC)
        self.assertEqual(size, len(payload))
        self.assertEqual(load_addr, 0x30000000)
        self.assertEqual(entry_addr, 0x300000E0)
        self.assertEqual(cksum, expected)
        self.assertEqual(flags, 0)

    def test_build_dualboot_cloned_v151(self):
        if not FW_V151.exists():
            self.skipTest("v1.51 res251.bin not available")
        stock = FW_V151.read_bytes()
        with tempfile.TemporaryDirectory() as td:
            out_path = Path(td) / "dualboot.bin"
            info = db.build_dualboot_firmware(
                stock_fw_path=FW_V151,
                output_path=out_path,
                trigger_key="F1",
                clone_version="1.52",
                clone_banner="110920-02",
            )
            data = out_path.read_bytes()
            self.assertEqual(len(data), info["total_bytes"])
            self.assertLessEqual(len(data), db.PART1_MAX_BYTES)

            # Stage 1 untouched everywhere except hook (0x0D64..0x0D67) and tail (0x0DAC..0x0FFF)
            self.assertEqual(data[:0x0D64], stock[:0x0D64])
            self.assertEqual(data[0x0D68:0x0DAC], stock[0x0D68:0x0DAC])
            # Hook instruction branches to 0xA0000DAC
            hook_word = struct.unpack_from("<I", data, 0x0D64)[0]
            self.assertEqual(hook_word, 0xEA000010)

            # Slot 1 SDRAM image is bit-for-bit identical to stock v1.51
            self.assertEqual(data[0x1000 : len(stock)], stock[0x1000:])
            # Padding up to 16 MiB is all zeros
            self.assertEqual(data[len(stock) : db.SLOT2_OFFSET], b"\x00" * (db.SLOT2_OFFSET - len(stock)))

            # Slot 2 DM5B header & payload verification
            hdr = data[db.SLOT2_OFFSET : db.SLOT2_OFFSET + 512]
            magic, size, load_addr, entry_addr, cksum, _ = struct.unpack_from("<6I", hdr, 0)
            self.assertEqual(magic, db.DM5B_MAGIC)
            self.assertEqual(size, len(stock) - 0x1000)
            self.assertEqual(load_addr, 0x30000000)
            self.assertEqual(entry_addr, 0x30000000)

            slot2 = data[db.SLOT2_OFFSET + 512 :]
            self.assertEqual(len(slot2), size)
            self.assertEqual(db.word_checksum32(slot2), cksum)

            # Verify all 3 version strings + UART0 banner were patched in Slot 2
            for file_off in db.V151_VERSION_OFFSETS:
                sdram_off = file_off - 0x1000
                self.assertEqual(slot2[sdram_off : sdram_off + 9], b"Ver 1.520")
            banner_off = db.V151_BANNER_OFFSET - 0x1000
            self.assertEqual(slot2[banner_off : banner_off + 9], b"110920-02")

            # Verify Slot 1 still has original v1.51 strings
            for file_off in db.V151_VERSION_OFFSETS:
                self.assertEqual(data[file_off : file_off + 9], b"Ver 1.510")
            self.assertEqual(data[db.V151_BANNER_OFFSET : db.V151_BANNER_OFFSET + 9], b"110920-01")

    def test_oversized_slot2_rejected(self):
        if not FW_V151.exists():
            self.skipTest("v1.51 res251.bin not available")
        with tempfile.TemporaryDirectory() as td:
            big = Path(td) / "too_big.bin"
            # > 48 MiB exceeds MAX_SLOT2_PAYLOAD & Partition 1 ceiling
            big.write_bytes(b"\x00" * (db.MAX_SLOT2_PAYLOAD + 4096))
            with self.assertRaises(ValueError):
                db.build_dualboot_firmware(
                    stock_fw_path=FW_V151,
                    output_path=Path(td) / "out.bin",
                    slot2_bin_path=big,
                )


if __name__ == "__main__":
    unittest.main()
