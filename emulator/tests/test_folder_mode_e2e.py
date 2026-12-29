#!/usr/bin/env python3
"""
Full-system QEMU E2E tests for the Olympus DM-5 Folder Mode C overlay.

Tests in true `boot=sram` dual-boot mode with BOTH virtual eMMC (C:) and virtual microSD (D:):
  1. Slot-1 recovery check: holding F1 at power-on boots unmodified stock v1.51 (`110920-01`).
  2. Slot-2 default boot (no key held): boots `110920-FM`, mounts both C: and D: (`vol=0x3`, `sd_det=1`),
     shows "Folder Mode" on Main Menu with non-silent Nuance TTS Voice Guidance.
  3. Deep arbitrary-folder browsing on D: (`Notes/Meeting_2026/Subfolder/deep_clip.wav`),
     parent cursor restore, `F3` Context Menu -> `New Folder` (`NEW_001`), `F2` Erase cancel &
     confirm, `C:` protected-path guardrails (`System` hidden, `A:`/`B:` never exposed), and
     native Recorder-mode `F1` return to Main Menu.
"""

from __future__ import annotations

import re
import sys
import tempfile
import time
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "emulator" / "control"))
sys.path.insert(0, str(REPO_ROOT / "emulator" / "tools"))
sys.path.insert(0, str(REPO_ROOT / "firmware_mod" / "tools"))

import build_emmc_image as emmc_builder  # noqa: E402
import build_mod_image as mod_builder  # noqa: E402
import build_sd_image as sd_builder  # noqa: E402
from dm5_protocol import DM5Emulator  # noqa: E402

FW_V151 = REPO_ROOT / "agent-trees/run-DM5-F/downloads/v151_extracted/st1_extracted/res251.bin"
ST2_DIR = REPO_ROOT / "agent-trees/run-DM5-F/downloads/v151_extracted/st2_extracted"


def _paced_shell(emu: DM5Emulator, cmd: str, wait_s: float = 1.0) -> str:
    emu.uart.read_all(clear=True)
    for ch in cmd:
        emu.uart.send(ch)
        time.sleep(0.015)
    emu.uart.send("\r")
    deadline = time.monotonic() + wait_s + 2.5
    out = ""
    while time.monotonic() < deadline:
        time.sleep(0.15)
        out += emu.uart.read_all(clear=True)
        if "\n> " in out or out.endswith("> "):
            break
    return out.strip()


class TestFolderModeE2E(unittest.TestCase):
    qmp_port = 4944
    uart_port = 4945
    ctl_port = 4946

    @classmethod
    def setUpClass(cls):
        if not FW_V151.exists() or not ST2_DIR.exists():
            raise unittest.SkipTest("v1.51 firmware or st2 assets not available")
        cls._tmp = tempfile.TemporaryDirectory()
        td = Path(cls._tmp.name)
        cls.mod_fw = td / "t2020_firm_folder_mode.bin"
        cls.emmc_img = td / "emmc_folder_mode.img"
        cls.sd_img = td / "sd_test.img"

        mod_builder.build_mod_firmware(
            stock_fw_path=FW_V151,
            output_path=cls.mod_fw,
            build_dir=td / "build",
            trigger_key="F1",
        )
        emmc_builder.build_emmc_image(
            firmware_path=cls.mod_fw,
            st2_dir=ST2_DIR,
            output_path=cls.emmc_img,
            region="us",
            model="DM-5",
        )
        sd_builder.build_sd_image(cls.sd_img, size_mib=64)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "_tmp"):
            cls._tmp.cleanup()

    def test_01_slot1_f1_hold_boots_unmodified_stock_v151(self):
        emu = DM5Emulator(qmp_port=self.qmp_port, uart_port=self.uart_port, ctl_port=self.ctl_port)
        try:
            emu.launch(
                fw_path=self.mod_fw,
                emmc_path=self.emmc_img,
                boot_mode="sram",
                boot_key="F1",
                wait_ready_s=25.0,
            )
            deadline = time.monotonic() + 60.0
            banner = ""
            while time.monotonic() < deadline:
                banner = emu.uart.read_all(clear=False)
                if "110920-01" in banner:
                    break
                time.sleep(0.25)
            self.assertIn("110920-01", banner, "Holding F1 at boot must run unmodified stock v1.51")
            self.assertNotIn("110920-FM", banner)
        finally:
            emu.close(terminate=True)

    def test_02_slot2_default_folder_mode_full_workflow_and_tts(self):
        emu = DM5Emulator(qmp_port=self.qmp_port + 10, uart_port=self.uart_port + 10, ctl_port=self.ctl_port + 10)
        try:
            emu.launch(
                fw_path=self.mod_fw,
                emmc_path=self.emmc_img,
                sd_path=self.sd_img,
                boot_mode="sram",
                boot_key=None,
                wait_ready_s=25.0,
            )
            deadline = time.monotonic() + 65.0
            banner = ""
            while time.monotonic() < deadline:
                banner = emu.uart.read_all(clear=False)
                st = emu.status()
                if "110920-FM" in banner and st.get("mmu") and st.get("ticks", 0) > 6500:
                    break
                time.sleep(0.3)
            self.assertIn("110920-FM", banner, "Default boot must start Slot-2 Folder Mode overlay")

            time.sleep(2.0)

            # Advance from Language wizard to First-Boot Clock Setting screen (PrefDateTime, Stage 0x73)
            # and verify instant component-only TTS (zero 2-second delay, never speaks full date & time).
            cs = ""
            for _ in range(4):
                emu.key_tap("OK", hold_ms=250)
                time.sleep(2.0)
                cs = _paced_shell(emu, "fmode clockstate", wait_s=0.6)
                if "field=4 " in cs and "y=2010" in cs:
                    break
            self.assertIn("field=4 ", cs, f"Expected to land on PrefDateTime Hour field, got: {cs}")

            # 1) UP on Hour -> immediate value-only speech ("1 AM"), loud audio
            emu.audio_drain()
            emu.key_tap("UP", hold_ms=150)
            aud_clk1 = emu.record_audio_wav(Path(self._tmp.name) / "tts_clock_up1.wav", seconds=0.9)
            self.assertGreater(aud_clk1["peak"], 1500, "Clock UP must speak immediately without 2s delay")

            # 2) Rapid second UP within warm hold -> warm=1, open=0ms, value-only ("2 AM")
            emu.audio_drain()
            emu.key_tap("UP", hold_ms=150)
            aud_clk2 = emu.record_audio_wav(Path(self._tmp.name) / "tts_clock_up2.wav", seconds=0.9)
            self.assertGreater(aud_clk2["peak"], 1500)
            cs_h = _paced_shell(emu, "fmode clockstate", wait_s=0.5)
            ts_h = _paced_shell(emu, "fmode ttsstats", wait_s=0.5)
            self.assertIn('spoken="2 AM"', cs_h, f"Expected value-only '2 AM', got: {cs_h}")
            self.assertIn("warm=1", ts_h, f"Expected warm reuse on rapid clock UP, got: {ts_h}")
            m_open_clk = re.search(r"open=(\d+)ms", ts_h)
            self.assertIsNotNone(m_open_clk, f"Missing open= in {ts_h}")
            self.assertLessEqual(int(m_open_clk.group(1)), 5, f"Expected <=5ms warm open, got: {ts_h}")
            self.assertIn("direct=1", ts_h)
            self.assertIn("abort=0", ts_h)

            # 3) RIGHT -> Minute (speaks label + value: "Minute 0"), then UP -> value-only ("1")
            emu.key_tap("RIGHT", hold_ms=150)
            time.sleep(0.5)
            cs_m0 = _paced_shell(emu, "fmode clockstate", wait_s=0.5)
            self.assertIn("field=5 ", cs_m0)
            self.assertIn('spoken="Minute 0"', cs_m0)

            emu.key_tap("UP", hold_ms=150)
            time.sleep(0.5)
            cs_m1 = _paced_shell(emu, "fmode clockstate", wait_s=0.5)
            self.assertIn("M=1 ", cs_m1)
            self.assertIn('spoken="1"', cs_m1)

            # 4) RIGHT -> Year ("Year 2010"), F2 -> toggle date format ("Month Day Year")
            emu.key_tap("RIGHT", hold_ms=150)
            time.sleep(0.5)
            cs_y = _paced_shell(emu, "fmode clockstate", wait_s=0.5)
            self.assertIn("field=1 ", cs_y)
            self.assertIn('spoken="Year 2010"', cs_y)

            emu.key_tap("F2", hold_ms=150)
            time.sleep(0.6)
            cs_df = _paced_shell(emu, "fmode clockstate", wait_s=0.5)
            self.assertIn("df=1 ", cs_df)
            self.assertIn('spoken="Month Day Year"', cs_df)

            # 5) Let "Month Day Year" finish EOS, then wait >2.2s and confirm the stock 2-second
            #    full-datetime timer NEVER triggers another utterance
            time.sleep(1.8)
            ts_clk_before = _paced_shell(emu, "fmode ttsstats", wait_s=0.5)
            emu.audio_drain()
            time.sleep(2.4)
            aud_clk_idle = emu.record_audio_wav(Path(self._tmp.name) / "tts_clock_idle.wav", seconds=0.5)
            ts_clk_after = _paced_shell(emu, "fmode ttsstats", wait_s=0.5)
            self.assertEqual(
                ts_clk_before, ts_clk_after,
                f"Stock 2s full-datetime timer must not trigger TTS: before={ts_clk_before!r} after={ts_clk_after!r}",
            )
            self.assertLess(aud_clk_idle["peak"], 200, "Audio must stay silent after 2s idle on clock screen")

            # Advance remaining first-boot wizards until Main Menu is active
            deadline = time.monotonic() + 45.0
            st_txt = ""
            while time.monotonic() < deadline:
                st_txt = _paced_shell(emu, "fmode status", wait_s=0.6)
                if "home=1" in st_txt:
                    break
                emu.key_tap("OK", hold_ms=250)
                time.sleep(2.0)
            self.assertIn("home=1", st_txt)
            self.assertIn("sd_det=1", st_txt)
            self.assertIn("vol=0x3", st_txt)

            # Wait for initial Home speech to settle (and warm-hold 1.5s to expire), then wrap UP
            # to item 7 (Folder Mode) and verify direct AUDDEV streaming, silence trim & zero errors.
            time.sleep(3.0)
            emu.uart.read_all(clear=True)
            emu.audio_drain()
            emu.key_tap("UP", hold_ms=250)
            wav_path = Path(self._tmp.name) / "tts_folder_mode.wav"
            aud = emu.record_audio_wav(wav_path, seconds=2.0)
            uart_home_up = emu.uart.read_all(clear=True)
            self.assertNotIn("tts cancel", uart_home_up)
            self.assertNotIn("rel err", uart_home_up)
            self.assertGreater(aud["peak"], 1500, "Nuance TTS should speak 'Folder Mode'")
            self.assertGreater(aud["rms"], 50.0)

            # Verify streaming TTS pipeline stats (direct AUDDEV @ 100%, trim telemetry, clean EOS)
            tts_st = _paced_shell(emu, "fmode ttsstats", wait_s=0.6)
            self.assertIn("ttsstats:", tts_st)
            self.assertIn("direct=1", tts_st)
            self.assertIn("trim=", tts_st)
            self.assertIn("abort=0", tts_st)
            self.assertNotIn("chunks=0", tts_st)

            # Verify warm DAC + AUDDEV handle lifecycle:
            # 1) Mid-speech abort reuse across GuideID (opcode 1) -> UTF-16 (opcode 2)
            emu.key_tap("DOWN", hold_ms=200)
            time.sleep(0.5)
            emu.audio_drain()
            emu.key_tap("UP", hold_ms=200)
            wav_warm = Path(self._tmp.name) / "tts_folder_mode_warm.wav"
            aud_warm = emu.record_audio_wav(wav_warm, seconds=1.4)
            self.assertGreater(aud_warm["peak"], 1500, "Warm-reused TTS should speak clearly")
            tts_warm = _paced_shell(emu, "fmode ttsstats", wait_s=0.6)
            self.assertIn("warm=1", tts_warm, f"Expected mid-speech warm reuse, got: {tts_warm}")
            m_open1 = re.search(r"open=(\d+)ms", tts_warm)
            self.assertIsNotNone(m_open1, f"Missing open= in {tts_warm}")
            self.assertLessEqual(int(m_open1.group(1)), 5, f"Expected <=5ms warm open, got: {tts_warm}")
            self.assertIn("direct=1", tts_warm)
            self.assertIn("abort=0", tts_warm)

            # 2) Post-EOS warm-hold reuse: let "Recorder" finish EOS (~0.8s), then tap UP (~1.05s)
            #    while TTSCNT is inside its 1.5 s warm-idle hold (no slow UART commands in between)
            emu.key_tap("DOWN", hold_ms=150)
            time.sleep(1.05)
            emu.audio_drain()
            emu.key_tap("UP", hold_ms=150)
            wav_warm2 = Path(self._tmp.name) / "tts_warm_post_eos.wav"
            aud_warm2 = emu.record_audio_wav(wav_warm2, seconds=1.4)
            self.assertGreater(aud_warm2["peak"], 1500, "Post-EOS warm-reused TTS should speak clearly")
            tts_warm2 = _paced_shell(emu, "fmode ttsstats", wait_s=0.6)
            self.assertIn("warm=1", tts_warm2, f"Expected post-EOS warm handle reuse, got: {tts_warm2}")
            m_open2 = re.search(r"open=(\d+)ms", tts_warm2)
            self.assertIsNotNone(m_open2, f"Missing open= in {tts_warm2}")
            self.assertLessEqual(int(m_open2.group(1)), 5, f"Expected <=5ms post-EOS warm open, got: {tts_warm2}")
            self.assertIn("direct=1", tts_warm2)
            self.assertIn("abort=0", tts_warm2)

            # 3) Idle release after >1.5 s silence: confirm handle & DAC release cleanly (warm=0)
            time.sleep(2.2)
            emu.audio_drain()
            _paced_shell(emu, "fmode speak cold check", wait_s=0.4)
            wav_cold = Path(self._tmp.name) / "tts_cold_after_idle.wav"
            aud_cold = emu.record_audio_wav(wav_cold, seconds=1.4)
            self.assertGreater(aud_cold["peak"], 1500, "Cold TTS after idle release should speak clearly")
            tts_cold = _paced_shell(emu, "fmode ttsstats", wait_s=0.6)
            self.assertIn("warm=0", tts_cold, f"Expected idle release (warm=0), got: {tts_cold}")
            self.assertIn("direct=1", tts_cold)
            self.assertIn("abort=0", tts_cold)

            st_txt = _paced_shell(emu, "fmode status", wait_s=0.6)
            self.assertIn("hcur=7", st_txt)

            # Enter Folder Mode -> verify drive picker shows ONLY C: and D: (never A:/B:)
            # and speaks "Folder Mode, Internal (C:)"
            emu.audio_drain()
            emu.key_tap("OK", hold_ms=250)
            wav_enter = Path(self._tmp.name) / "tts_enter_fmode.wav"
            aud_enter = emu.record_audio_wav(wav_enter, seconds=2.2)
            self.assertGreater(aud_enter["peak"], 1500, "Nuance TTS should speak on entering Folder Mode")
            ui_root = _paced_shell(emu, "fmode ui", wait_s=0.8)
            self.assertIn("Internal (C:)", ui_root)
            self.assertIn("SD Card (D:)", ui_root)
            self.assertNotIn("(A:)", ui_root)
            self.assertNotIn("(B:)", ui_root)

            # Enter C: -> verify System is hidden and rapid keypresses never deadlock TTS/UI
            emu.key_tap("OK", hold_ms=250)
            time.sleep(1.0)
            ui_c = _paced_shell(emu, "fmode ui", wait_s=0.8)
            self.assertIn("RECORDER", ui_c)
            self.assertNotIn("System", ui_c)

            emu.uart.read_all(clear=True)
            for _ in range(15):
                emu.key_tap("DOWN", hold_ms=100)
                time.sleep(0.12)
            time.sleep(1.2)
            uart_stress = emu.uart.read_all(clear=True)
            self.assertNotIn("tts cancel", uart_stress)
            self.assertNotIn("rel err", uart_stress)
            ui_before = _paced_shell(emu, "fmode ui", wait_s=0.8)
            emu.key_tap("DOWN", hold_ms=200)
            time.sleep(0.8)
            ui_after = _paced_shell(emu, "fmode ui", wait_s=0.8)
            self.assertNotEqual(
                [l for l in ui_before.splitlines() if "cursor=" in l],
                [l for l in ui_after.splitlines() if "cursor=" in l],
                "UI cursor must remain responsive after 15 rapid keypresses",
            )

            # Back up to drive picker (LEFT), then enter SD Card (D:)
            emu.key_tap("LEFT", hold_ms=250)
            time.sleep(0.8)
            emu.key_tap("DOWN", hold_ms=250)
            time.sleep(0.6)
            emu.key_tap("OK", hold_ms=250)
            time.sleep(1.0)
            ui_d = _paced_shell(emu, "fmode ui", wait_s=0.8)
            self.assertIn("Notes", ui_d)
            self.assertIn("root_memo.wav", ui_d)
            self.assertNotIn("SYSTEM", ui_d)

            # Native Vocalizer rate control: 200 % must program rate=200 (rrc=0), stay on direct
            # AUDDEV (no AUDSOD), and synthesize markedly faster than 100 %.
            def _speak_stats(pct: int) -> str:
                _paced_shell(emu, f"fmode ttsspeed {pct}", wait_s=0.3)
                emu.audio_drain()
                _paced_shell(emu, "fmode speak The quick brown fox jumps over the lazy dog", wait_s=0.3)
                time.sleep(6.0)
                return _paced_shell(emu, "fmode ttsstats", wait_s=0.5)
            try:
                ts_r100 = _speak_stats(100)
                ts_r200 = _speak_stats(200)
                ts_r600 = _speak_stats(600)
            finally:
                _paced_shell(emu, "fmode ttsspeed 0", wait_s=0.3)
            self.assertIn("rate=100 rrc=0", ts_r100)
            self.assertIn("rate=200 rrc=0", ts_r200)
            self.assertIn("direct=1", ts_r200, f"200% must use native rate, not AUDSOD: {ts_r200}")
            self.assertIn("rate=400 rrc=0", ts_r600)  # 600% = native 400 + AUDSOD 150% residual
            eos100 = int(re.search(r"eos=(\d+)ms", ts_r100).group(1))
            eos200 = int(re.search(r"eos=(\d+)ms", ts_r200).group(1))
            self.assertLess(eos200 * 1.5, eos100, f"200% should be much shorter: {ts_r100} vs {ts_r200}")

            # Navigate 3 levels deep into D:/Notes/Meeting_2026/Subfolder
            # Notes is at index 4 (AUDIOBOOK=0, DAISY=1, IMAGE=2, Music=3, Notes=4)
            for _ in range(4):
                emu.key_tap("DOWN", hold_ms=200)
                time.sleep(0.35)
            emu.key_tap("OK", hold_ms=250)  # -> D:/Notes
            time.sleep(0.9)
            ui_notes = _paced_shell(emu, "fmode ui", wait_s=0.8)
            self.assertIn("Meeting_2026", ui_notes)

            emu.key_tap("OK", hold_ms=250)  # -> D:/Notes/Meeting_2026
            time.sleep(0.9)
            ui_mtg = _paced_shell(emu, "fmode ui", wait_s=0.8)
            self.assertIn("Subfolder", ui_mtg)
            self.assertIn("intro.wav", ui_mtg)

            emu.key_tap("OK", hold_ms=250)  # -> D:/Notes/Meeting_2026/Subfolder
            time.sleep(0.9)
            ui_sub = _paced_shell(emu, "fmode ui", wait_s=0.8)
            self.assertIn("deep_clip.wav (AUDIO)", ui_sub)
            st_sub = _paced_shell(emu, "fmode status", wait_s=0.6)
            self.assertIn("depth=4", st_sub)

            # F3 Context Menu -> OK (New Folder opens Voice-Guide text editor instead of auto-naming)
            emu.key_tap("F3", hold_ms=250)
            time.sleep(0.7)
            self.assertIn("state=1", _paced_shell(emu, "fmode status", wait_s=0.6))
            emu.key_tap("OK", hold_ms=250)
            time.sleep(0.8)
            self.assertIn("state=8", _paced_shell(emu, "fmode status", wait_s=0.6))
            es0 = _paced_shell(emu, "fmode editstate", wait_s=0.6)
            self.assertIn("active=1", es0)
            self.assertIn("len=0", es0)
            self.assertIn('text=""', es0)

            # Empty name must be rejected while staying in the editor
            emu.key_tap("OK", hold_ms=250)
            time.sleep(0.6)
            es_err = _paced_shell(emu, "fmode editstate", wait_s=0.6)
            self.assertIn("active=1", es_err)
            self.assertIn('err="Name cannot be empty"', es_err)

            # Type "Ab1": F3->ABC, UP->'A', RIGHT, F3->123? No, cycle F3: abc->ABC->123->SYM->abc
            emu.key_tap("F3", hold_ms=150)  # -> ABC
            time.sleep(0.3)
            emu.key_tap("UP", hold_ms=150)  # -> 'A' (spoken "capital A")
            time.sleep(0.4)
            es_a = _paced_shell(emu, "fmode editstate", wait_s=0.5)
            self.assertIn('text="A"', es_a)
            self.assertIn('spoken="capital A"', es_a)

            emu.key_tap("RIGHT", hold_ms=150)  # -> append slot ("end")
            time.sleep(0.3)
            emu.key_tap("F3", hold_ms=150)  # -> 123
            time.sleep(0.3)
            emu.key_tap("F3", hold_ms=150)  # -> SYM
            time.sleep(0.3)
            emu.key_tap("F3", hold_ms=150)  # -> abc
            time.sleep(0.3)
            emu.key_tap("UP", hold_ms=150)  # -> 'a'
            time.sleep(0.25)
            emu.key_tap("UP", hold_ms=150)  # -> 'b'
            time.sleep(0.25)
            emu.key_tap("RIGHT", hold_ms=150)  # -> append slot
            time.sleep(0.25)
            emu.key_tap("F3", hold_ms=150)  # -> ABC
            time.sleep(0.25)
            emu.key_tap("F3", hold_ms=150)  # -> 123
            time.sleep(0.25)
            emu.key_tap("UP", hold_ms=150)  # -> '0'
            time.sleep(0.25)
            emu.key_tap("UP", hold_ms=150)  # -> '1'
            time.sleep(0.35)

            # VOICE button reads back full text, cursor char, and charset audibly
            emu.audio_drain()
            emu.key_tap("VOICE", hold_ms=200)
            aud_ed = emu.record_audio_wav(Path(self._tmp.name) / "tts_edit_readback.wav", seconds=1.6)
            self.assertGreater(aud_ed["peak"], 1500, "VOICE key in text editor must speak readback")
            es_rb = _paced_shell(emu, "fmode editstate", wait_s=0.5)
            self.assertIn('text="Ab1"', es_rb)
            self.assertIn('spoken="Ab1, cursor at 1, numbers"', es_rb)

            # Save new folder "Ab1"
            emu.key_tap("OK", hold_ms=250)
            time.sleep(1.0)
            self.assertIn("state=0", _paced_shell(emu, "fmode status", wait_s=0.6))
            ui_after_mk = _paced_shell(emu, "fmode ui", wait_s=0.8)
            self.assertIn("Ab1 (DIR)", ui_after_mk)
            self.assertNotIn("NEW_001", ui_after_mk)

            # Rename "Ab1" -> "Ab2" via Context Menu (F3 -> DOWN -> OK)
            emu.key_tap("F3", hold_ms=250)
            time.sleep(0.6)
            emu.key_tap("DOWN", hold_ms=200)  # Rename
            time.sleep(0.4)
            emu.key_tap("OK", hold_ms=250)
            time.sleep(0.8)
            es_ren = _paced_shell(emu, "fmode editstate", wait_s=0.6)
            self.assertIn("active=1", es_ren)
            self.assertIn('text="Ab1"', es_ren)

            emu.key_tap("LEFT", hold_ms=150)  # move onto '1'
            time.sleep(0.25)
            emu.key_tap("F3", hold_ms=150)    # -> ABC
            time.sleep(0.25)
            emu.key_tap("F3", hold_ms=150)    # -> 123
            time.sleep(0.25)
            emu.key_tap("UP", hold_ms=150)    # '1' -> '2'
            time.sleep(0.35)
            self.assertIn('text="Ab2"', _paced_shell(emu, "fmode editstate", wait_s=0.5))

            # STOP cancels rename, keeping "Ab1"
            emu.key_tap("STOP", hold_ms=250)
            time.sleep(0.7)
            self.assertIn("Ab1 (DIR)", _paced_shell(emu, "fmode ui", wait_s=0.8))

            # Rename "Ab1" -> "ab1" (case-only FAT32 rename!) and confirm
            emu.key_tap("F3", hold_ms=250)
            time.sleep(0.6)
            emu.key_tap("DOWN", hold_ms=200)
            time.sleep(0.4)
            emu.key_tap("OK", hold_ms=250)
            time.sleep(0.7)
            for _ in range(3):
                emu.key_tap("LEFT", hold_ms=150)  # move to 'A'
                time.sleep(0.25)
            emu.key_tap("UP", hold_ms=150)  # 'A' not in abc -> 'a'
            time.sleep(0.3)
            self.assertIn('text="ab1"', _paced_shell(emu, "fmode editstate", wait_s=0.5))
            emu.key_tap("OK", hold_ms=250)
            time.sleep(1.0)
            ui_case = _paced_shell(emu, "fmode ui", wait_s=0.8)
            self.assertIn("ab1 (DIR)", ui_case)

            # Test F1 delete & F2 insert space on rename: "ab1" -> "b 1"
            emu.key_tap("F3", hold_ms=250)
            time.sleep(0.6)
            emu.key_tap("DOWN", hold_ms=200)
            time.sleep(0.4)
            emu.key_tap("OK", hold_ms=250)
            time.sleep(0.7)
            for _ in range(3):
                emu.key_tap("LEFT", hold_ms=150)  # move to 'a'
                time.sleep(0.25)
            emu.key_tap("F1", hold_ms=150)  # delete 'a' -> "b1", cursor on 'b'
            time.sleep(0.3)
            emu.key_tap("RIGHT", hold_ms=150)  # move to '1'
            time.sleep(0.25)
            emu.key_tap("F2", hold_ms=150)  # insert space -> "b 1"
            time.sleep(0.3)
            self.assertIn('text="b 1"', _paced_shell(emu, "fmode editstate", wait_s=0.5))
            emu.key_tap("OK", hold_ms=250)
            time.sleep(1.0)
            ui_ren_dir = _paced_shell(emu, "fmode ui", wait_s=0.8)
            self.assertIn("b 1 (DIR)", ui_ren_dir)

            # F2 Erase -> STOP (Cancel) -> "b 1" preserved
            emu.key_tap("F2", hold_ms=250)
            time.sleep(0.7)
            self.assertIn("state=2", _paced_shell(emu, "fmode status", wait_s=0.6))
            emu.key_tap("STOP", hold_ms=250)
            time.sleep(0.7)
            self.assertIn("b 1 (DIR)", _paced_shell(emu, "fmode ui", wait_s=0.8))

            # F2 Erase -> OK (Confirm) -> "b 1" removed
            emu.key_tap("F2", hold_ms=250)
            time.sleep(0.7)
            emu.key_tap("OK", hold_ms=250)
            time.sleep(1.0)
            self.assertNotIn("b 1", _paced_shell(emu, "fmode ui", wait_s=0.8))

            # Rename audio file "deep_clip.wav" -> verifies .wav suffix is preserved automatically
            emu.key_tap("F3", hold_ms=250)
            time.sleep(0.6)
            emu.key_tap("DOWN", hold_ms=200)
            time.sleep(0.4)
            emu.key_tap("OK", hold_ms=250)
            time.sleep(0.8)
            es_wav = _paced_shell(emu, "fmode editstate", wait_s=0.6)
            self.assertIn('text="deep_clip"', es_wav)
            self.assertIn('suffix=".wav"', es_wav)
            emu.key_tap("F1", hold_ms=150)  # delete 'p' -> "deep_cli"
            time.sleep(0.3)
            emu.key_tap("OK", hold_ms=250)
            time.sleep(1.0)
            ui_wav = _paced_shell(emu, "fmode ui", wait_s=0.8)
            self.assertIn("deep_cli.wav (AUDIO)", ui_wav)
            self.assertNotIn("deep_clip.wav", ui_wav)

            # F1 returns directly to Main Menu with Folder Mode focused (native Recorder parity)
            emu.key_tap("F1", hold_ms=250)
            time.sleep(1.2)
            st_home = _paced_shell(emu, "fmode status", wait_s=0.6)
            self.assertIn("home=1", st_home)
            self.assertIn("hcur=7", st_home)
            self.assertIn("active=0", st_home)
        finally:
            emu.close(terminate=True)


if __name__ == "__main__":
    unittest.main()
