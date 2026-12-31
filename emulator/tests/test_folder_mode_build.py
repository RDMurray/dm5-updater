#!/usr/bin/env python3
"""Unit & build verification tests for the Olympus DM-5 Folder Mode C overlay."""

from __future__ import annotations

import hashlib
import struct
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "firmware_mod" / "tools"))
sys.path.insert(0, str(REPO_ROOT / "emulator" / "tools"))

import build_dualboot_image as db  # noqa: E402
import build_mod_image as mod_builder  # noqa: E402

FW_V151 = REPO_ROOT / "build/v151/st1/res251.bin"


class TestFolderModeBuild(unittest.TestCase):
    def test_compile_and_package_dualboot_overlay(self):
        if not FW_V151.exists():
            self.skipTest("Stock v1.51 firmware not present")

        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            out_fw = td_path / "t2020_firm_folder_mode.bin"
            build_dir = td_path / "build"

            info = mod_builder.build_mod_firmware(
                stock_fw_path=FW_V151,
                output_path=out_fw,
                build_dir=build_dir,
                trigger_key="F1",
            )

            self.assertTrue(out_fw.exists())
            self.assertLess(info["overlay_total_bytes"], mod_builder.OVERLAY_MAX_BYTES)
            self.assertGreater(info["overlay_load_bytes"], 4096)

            fw_bytes = out_fw.read_bytes()
            stock_bytes = FW_V151.read_bytes()

            # 1. Slot 1 (SDRAM image [0x1000..0xDF140B]) MUST be 100% unmodified stock v1.51!
            self.assertEqual(
                hashlib.sha256(fw_bytes[0x1000 : len(stock_bytes)]).hexdigest(),
                hashlib.sha256(stock_bytes[0x1000:]).hexdigest(),
                "Slot 1 stock v1.51 SDRAM image must remain bit-identical",
            )

            # 2. Verify DM5B header at 16 MiB offset
            hdr = fw_bytes[db.SLOT2_OFFSET : db.SLOT2_OFFSET + db.SECTOR_SIZE]
            magic, size, load_addr, entry_addr, cksum, flags = struct.unpack_from("<6I", hdr, 0)
            self.assertEqual(magic, db.DM5B_MAGIC)
            self.assertEqual(load_addr, mod_builder.SDRAM_BASE)
            self.assertEqual(entry_addr, int(info["relocator_va"], 16))
            self.assertEqual(flags, 0)

            slot2_payload = fw_bytes[db.SLOT2_OFFSET + db.SECTOR_SIZE : db.SLOT2_OFFSET + db.SECTOR_SIZE + size]
            self.assertEqual(db.word_checksum32(slot2_payload), cksum)

            # 3. Verify cached heap upper bound patched to 0x33600000 while uncached DMA stays 0x33800000
            heap_top = struct.unpack_from("<I", slot2_payload, 0x30000284 - mod_builder.SDRAM_BASE)[0]
            dma_base = struct.unpack_from("<I", slot2_payload, 0x3008DF50 - mod_builder.SDRAM_BASE)[0]
            self.assertEqual(heap_top, 0x33600000)
            self.assertEqual(dma_base, 0x33800000)

            # 4. Verify all exported hook symbols are inside 0x33600000..0x337FFFFF
            syms = mod_builder.parse_elf_symbols(Path(info["overlay_elf"]))
            for sym_name in [
                "hook_shell_init",
                "hook_home_get_count",
                "hook_home_get_guide_id",
                "hook_home_redraw",
                "hook_home_on_enter",
                "hook_home_on_event",
                "hook_pic_on_enter",
                "hook_pic_on_event",
                "hook_key_poll_get_stage",
                "fmode_key_poll_stage_id",
                "hook_pref_play_on_enter",
                "hook_pref_play_on_event",
                "hook_pref_play_redraw",
                "hook_pref_play_get_guide_id",
                "hook_audenc_fopen",
                "rb_player_start_at",
                "rb_player_seek_to_ms",
                "rb_wav_codec_run",
                "rb_flac_codec_run",
                "rb_vorbis_codec_run",
                "rb_opus_codec_run",
                "rb_aac_codec_run",
                "rb_alac_codec_run",
                "rb_wavpack_codec_run",
                "rb_mpa_codec_run",
            ]:
                self.assertIn(sym_name, syms)
                addr = syms[sym_name]
                self.assertGreaterEqual(addr, mod_builder.OVERLAY_BASE)
                self.assertLess(addr, mod_builder.OVERLAY_BASE + mod_builder.OVERLAY_MAX_BYTES)


if __name__ == "__main__":
    unittest.main()
