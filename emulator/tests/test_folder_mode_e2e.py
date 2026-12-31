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
import struct
import sys
import tempfile
import time
import unittest
import wave
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "emulator" / "control"))
sys.path.insert(0, str(REPO_ROOT / "emulator" / "tools"))
sys.path.insert(0, str(REPO_ROOT / "firmware_mod" / "tools"))

import build_emmc_image as emmc_builder  # noqa: E402
import build_mod_image as mod_builder  # noqa: E402
import build_sd_image as sd_builder  # noqa: E402
from dm5_protocol import DM5Emulator  # noqa: E402

FW_V151 = REPO_ROOT / "build/v151/st1/res251.bin"
ST2_DIR = REPO_ROOT / "build/v151/st2"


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


def _drain_all_audio(emu: DM5Emulator) -> None:
    """Drain QEMU's entire audio ring (each audio_drain call returns at most 64 KiB)."""
    for _ in range(40):
        pcm, _, _, _ = emu.audio_drain()
        if len(pcm) < 65536:
            break


def _measure_tone_hz(wav_path: Path, hw_sr: int) -> tuple[float, int, str]:
    """Measure dominant sine-wave frequency (using hw_sr) and peak amplitude from captured stereo PCM."""
    with wave.open(str(wav_path), "rb") as wf:
        raw = wf.readframes(wf.getnframes())
    n_samples = len(raw) // 4
    if n_samples < 400:
        return 0.0, 0, f"short n={n_samples}"
    # Unpack left channel (int16_t stereo interleaved)
    left = struct.unpack(f"<{n_samples * 2}h", raw)[0::2]
    # Trim leading/trailing 15% to avoid start/stop transients
    lo = n_samples * 15 // 100
    hi = n_samples * 85 // 100
    seg = left[lo:hi]
    peak = max(abs(x) for x in seg) if seg else 0
    if peak < 500:
        return 0.0, peak, f"quiet n={n_samples} peak={peak}"
    thresh = peak // 4
    state = 0
    crossings: list[int] = []
    for idx, v in enumerate(seg):
        if state <= 0 and v > thresh:
            if state == -1:
                crossings.append(idx)
            state = 1
        elif state >= 0 and v < -thresh:
            state = -1
    if len(crossings) < 4:
        return 0.0, peak, f"few_zc={len(crossings)} n={n_samples} peak={peak} head={seg[:16]}"
    periods = [crossings[i + 1] - crossings[i] for i in range(len(crossings) - 1)]
    periods_sorted = sorted(periods)
    med_p = periods_sorted[len(periods_sorted) // 2]
    avg_p = (crossings[-1] - crossings[0]) / float(len(crossings) - 1)
    zeros = sum(1 for x in seg if abs(x) < 16)
    diag = (
        f"n={n_samples} zc={len(crossings)} avg_p={avg_p:.1f} med_p={med_p} "
        f"min_p={periods_sorted[0]} max_p={periods_sorted[-1]} "
        f"zero_pct={100.0*zeros/len(seg):.1f}% p_head={periods[:12]} s_head={seg[:16]}"
    )
    return (float(hw_sr) / avg_p) if avg_p > 0 else 0.0, peak, diag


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

    def test_03_rockbox_multiformat_playback_and_pref_play(self):
        """Verify Rockbox multi-format playback (44.1/48/96/22.05kHz, 16/24-bit, WAV/AIFF/FLAC/OGG/Opus/M4A AAC & ALAC/ADTS AAC/WavPack/MP3),
        WMA on DSP, pause/resume, and persistent MP3 Decoder toggle in both PrefPlay.c and F3 Context Menu."""
        td = Path(self._tmp.name)
        sd_multi = td / "sd_multiformat.img"
        fixtures = sd_builder.make_multiformat_fixtures(duration_s=4.0)
        sd_builder.build_sd_image(sd_multi, size_mib=64, files=fixtures)

        emu = DM5Emulator(qmp_port=self.qmp_port + 20, uart_port=self.uart_port + 20, ctl_port=self.ctl_port + 20)
        try:
            emu.launch(
                fw_path=self.mod_fw,
                emmc_path=self.emmc_img,
                sd_path=sd_multi,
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
            self.assertIn("110920-FM", banner)
            time.sleep(1.5)

            # Advance through first-boot wizards to Main Menu
            deadline = time.monotonic() + 45.0
            st_txt = ""
            while time.monotonic() < deadline:
                st_txt = _paced_shell(emu, "fmode status", wait_s=0.6)
                if "home=1" in st_txt:
                    break
                emu.key_tap("OK", hold_ms=250)
                time.sleep(1.8)
            self.assertIn("home=1", st_txt)
            self.assertIn("sd_det=1", st_txt)

            # 1) Verify default MP3 decoder preference is DSP
            mp3_def = _paced_shell(emu, "fmode mp3dec", wait_s=0.5)
            self.assertIn("mp3dec=dsp", mp3_def)

            # 2) Test Stock Settings -> Playback Menu (PrefPlay.c):
            #    On Olympus DM-5 Main Menu, item 6 (2x UP from 0, right before item 7 = Folder Mode)
            #    is Settings (PrefTop, stage 0x19). Inside PrefTop, item 1 (DOWN -> OK) is Play Menu (PrefPlay.c).
            time.sleep(1.5)
            emu.uart.read_all(clear=True)
            emu.key_tap("UP", hold_ms=200)    # 0 -> 7 (Folder Mode)
            time.sleep(0.5)
            emu.key_tap("UP", hold_ms=200)    # 7 -> 6 (Settings / PrefTop)
            time.sleep(0.6)
            emu.key_tap("OK", hold_ms=250)    # Enter PrefTop (Settings)
            time.sleep(1.2)
            emu.key_tap("DOWN", hold_ms=200)  # PrefTop cursor 0 (Rec Menu) -> 1 (Play Menu)
            time.sleep(0.6)
            emu.key_tap("OK", hold_ms=250)    # Enter PrefPlay.c
            time.sleep(1.2)
            pp0 = _paced_shell(emu, "fmode prefplay", wait_s=0.5)
            uart_pp = emu.uart.read_all(clear=True)
            self.assertIn("active=1", pp0, f"Failed to enter PrefPlay via Home[6]->DOWN->OK: pp={pp0!r} uart={uart_pp!r}")
            self.assertIn("count=9", pp0, f"PrefPlay should have 9 items (8 stock + MP3 Decoder): {pp0}")
            self.assertIn("mp3dec=dsp", pp0)

            # Wrap UP to index 8 ("MP3 Decoder"), verify Voice Guidance speaks & OK toggles to Rockbox
            emu.audio_drain()
            emu.key_tap("UP", hold_ms=200)
            aud_pp = emu.record_audio_wav(td / "tts_prefplay_mp3dec.wav", seconds=1.6)
            self.assertGreater(aud_pp["peak"], 1500, "PrefPlay MP3 Decoder item should speak via TTS")
            pp_cur8 = _paced_shell(emu, "fmode prefplay", wait_s=0.5)
            self.assertIn("cur=8", pp_cur8, f"Expected cursor on item 8: {pp_cur8}")

            emu.audio_drain()
            emu.key_tap("OK", hold_ms=250)
            aud_pp_tog = emu.record_audio_wav(td / "tts_prefplay_toggle.wav", seconds=1.2)
            self.assertGreater(aud_pp_tog["peak"], 1500, "Toggling MP3 Decoder in PrefPlay must speak new value")
            pp_rb = _paced_shell(emu, "fmode prefplay", wait_s=0.5)
            self.assertIn("mp3dec=rockbox", pp_rb, f"Expected rockbox after PrefPlay OK toggle: {pp_rb}")

            # Toggle back to DSP via OK, then exit PrefPlay -> Home (F3 closes Settings directly)
            emu.key_tap("OK", hold_ms=250)
            time.sleep(0.8)
            self.assertIn("mp3dec=dsp", _paced_shell(emu, "fmode prefplay", wait_s=0.5))

            emu.key_tap("F3", hold_ms=250)  # Exit Settings -> Home
            time.sleep(1.5)
            self.assertIn("home=1", _paced_shell(emu, "fmode status", wait_s=0.5))

            # 3) Enter Folder Mode -> SD Card (D:) -> TestAudio/
            for _ in range(8):
                st_h = _paced_shell(emu, "fmode status", wait_s=0.4)
                if "hcur=7" in st_h:
                    break
                emu.key_tap("DOWN", hold_ms=150)
                time.sleep(0.4)
            self.assertIn("hcur=7", _paced_shell(emu, "fmode status", wait_s=0.4))
            emu.key_tap("OK", hold_ms=250)  # Enter Folder Mode
            time.sleep(1.0)
            emu.key_tap("DOWN", hold_ms=200)  # SD Card (D:)
            time.sleep(0.6)
            emu.key_tap("OK", hold_ms=250)  # Open D:
            time.sleep(1.0)

            # Find TestAudio in D: root
            ui_d = _paced_shell(emu, "fmode ui", wait_s=0.8)
            self.assertIn("TestAudio", ui_d, f"TestAudio missing from D: listing: {ui_d}")
            m_ta = re.search(r"\[(\d+)\][*\s]+TestAudio", ui_d)
            self.assertIsNotNone(m_ta, f"Could not parse TestAudio index from: {ui_d}")
            ta_idx = int(m_ta.group(1))
            for _ in range(ta_idx):
                emu.key_tap("DOWN", hold_ms=150)
                time.sleep(0.25)
            emu.key_tap("OK", hold_ms=250)  # Enter D:/TestAudio
            time.sleep(1.0)

            ui_ta = _paced_shell(emu, "fmode ui", wait_s=1.0)
            expected_files = [
                ("01_wav_44k16.wav",    "rockbox", "WAV",        44100, 440.0),
                ("02_wav_48k24.wav",    "rockbox", "WAV",        48000, 523.0),
                ("03_wav_96k24.wav",    "rockbox", "WAV",        48000, 659.0),
                ("04_wav_22k_mono.wav", "rockbox", "WAV",        44100, 587.0),
                ("05_aiff_48k24.aiff",  "rockbox", "AIFF",       48000, 784.0),
                ("06_flac_48k24.flac",  "rockbox", "FLAC",       48000, 494.0),
                ("07_vorbis_44k.ogg",   "rockbox", "Ogg Vorbis", 44100, 554.0),
                ("08_opus_48k.opus",    "rockbox", "Opus",       48000, 622.0),
                ("09_aac_44k.m4a",      "rockbox", "AAC",        44100, 698.0),
                ("10_alac_48k.m4a",     "rockbox", "ALAC",       48000, 740.0),
                ("11_wavpack_48k24.wv", "rockbox", "WavPack",    48000, 830.0),
                ("12_mp3_48k.mp3",      "dsp",     "MP3",        48000, 440.0),
                ("13_wma_44k.wma",      "dsp",     "WMA",        44100, 523.0),
                ("14_aac_44k.aac",      "rockbox", "AAC",        44100, 880.0),
            ]
            for fname, _, _, _, _ in expected_files:
                self.assertIn(f"{fname} (AUDIO)", ui_ta, f"{fname} not detected as AUDIO in:\n{ui_ta}")

            # 4) Verify every Rockbox format & DSP format plays with exact sample-rate & pitch!
            for idx, (fname, exp_backend, exp_codec, exp_hw_sr, exp_hz) in enumerate(expected_files):
                if idx > 0:
                    emu.key_tap("DOWN", hold_ms=150)
                    time.sleep(0.3)

                _drain_all_audio(emu)
                emu.uart.read_all(clear=True)
                emu.key_tap("OK", hold_ms=250)  # Start playback
                time.sleep(0.6)
                uart_start = emu.uart.read_all(clear=True)
                pi = _paced_shell(emu, "fmode playinfo", wait_s=0.5)
                if f"backend={exp_backend}" not in pi:
                    st_dbg = _paced_shell(emu, "fmode status", wait_s=0.4)
                    ui_dbg = _paced_shell(emu, "fmode ui", wait_s=0.5)
                    self.fail(f"{fname}: wrong backend in {pi} (uart={uart_start!r} st={st_dbg!r} ui={ui_dbg!r})")
                self.assertIn(f"hw_sr={exp_hw_sr}", pi, f"{fname}: wrong hw_sr in {pi}")
                self.assertIn("active=1", pi, f"{fname}: playback not active in {pi}")
                if exp_backend == "rockbox":
                    self.assertIn(f"codec={exp_codec}", pi, f"{fname}: wrong codec in {pi}")
                    _drain_all_audio(emu)
                    wav_out = td / f"play_{idx:02d}_{fname}.wav"
                    emu.record_audio_wav(wav_out, seconds=0.8)
                    meas_hz, peak, diag = _measure_tone_hz(wav_out, exp_hw_sr)
                    self.assertGreater(peak, 2500, f"{fname}: decoded PCM too quiet (peak={peak}, diag={diag}, pi={pi})")
                    self.assertAlmostEqual(
                        meas_hz,
                        exp_hz,
                        delta=exp_hz * 0.04,
                        msg=f"{fname}: wrong pitch (got {meas_hz:.1f} Hz vs expected {exp_hz:.1f} Hz, hw_sr={exp_hw_sr}, diag={diag}, pi={pi})",
                    )

                    # On 48k/24-bit WAV (index 1), also test Pause -> Resume!
                    if idx == 1:
                        emu.key_tap("OK", hold_ms=200)  # Pause
                        time.sleep(0.5)
                        pi_p = _paced_shell(emu, "fmode playinfo", wait_s=0.5)
                        self.assertIn("paused=1", pi_p, f"Expected paused=1: {pi_p}")
                        _drain_all_audio(emu)
                        aud_p = emu.record_audio_wav(td / "play_paused.wav", seconds=0.4)
                        self.assertLess(aud_p["peak"], 300, f"Paused playback must be silent: {aud_p}")

                        emu.key_tap("OK", hold_ms=200)  # Resume
                        time.sleep(0.4)
                        pi_r = _paced_shell(emu, "fmode playinfo", wait_s=0.5)
                        self.assertIn("paused=0", pi_r, f"Expected paused=0 after resume: {pi_r}")
                        _drain_all_audio(emu)
                        wav_r = td / "play_resumed.wav"
                        emu.record_audio_wav(wav_r, seconds=0.6)
                        hz_r, peak_r, diag_r = _measure_tone_hz(wav_r, exp_hw_sr)
                        self.assertGreater(peak_r, 2500, f"Resumed playback must output audio: {diag_r}")
                        self.assertAlmostEqual(hz_r, exp_hz, delta=exp_hz * 0.04, msg=diag_r)

                # Stop playback, verify clean stop, then press F1 (List) to return to browser
                emu.key_tap("STOP", hold_ms=250)
                time.sleep(0.6)
                pi_stop = _paced_shell(emu, "fmode playinfo", wait_s=0.5)
                self.assertIn("active=0", pi_stop, f"{fname}: failed to stop cleanly: {pi_stop}")
                emu.key_tap("F1", hold_ms=250)
                time.sleep(0.5)

            # 5) Test Folder Mode F3 Context Menu MP3 Decoder toggle (index 4) -> Rockbox!
            #    Move cursor back up 2 entries from 14_aac (idx 13) -> 12_mp3_48k.mp3 (idx 11)
            emu.key_tap("UP", hold_ms=150)
            time.sleep(0.25)
            emu.key_tap("UP", hold_ms=150)
            time.sleep(0.35)

            emu.key_tap("F3", hold_ms=250)  # Open Browse Context Menu
            time.sleep(0.6)
            for _ in range(4):              # 0=New, 1=Rename, 2=Delete, 3=Record, 4=MP3 Decoder
                emu.key_tap("DOWN", hold_ms=150)
                time.sleep(0.25)
            emu.key_tap("OK", hold_ms=250)  # Toggle DSP -> Rockbox
            time.sleep(0.8)
            self.assertIn("mp3dec=rockbox", _paced_shell(emu, "fmode mp3dec", wait_s=0.5))
            emu.key_tap("STOP", hold_ms=200)  # Close context menu back to browser
            time.sleep(0.5)

            # Play 12_mp3_48k.mp3 again -> MUST now decode via Rockbox libmad at 48 kHz & 440 Hz!
            _drain_all_audio(emu)
            emu.key_tap("OK", hold_ms=250)
            time.sleep(0.6)
            pi_mp3_rb = _paced_shell(emu, "fmode playinfo", wait_s=0.5)
            self.assertIn("backend=rockbox", pi_mp3_rb, f"MP3 must use Rockbox when toggled: {pi_mp3_rb}")
            self.assertIn("codec=MP3", pi_mp3_rb)
            self.assertIn("hw_sr=48000", pi_mp3_rb)
            self.assertIn("active=1", pi_mp3_rb)
            _drain_all_audio(emu)
            wav_mp3 = td / "play_mp3_rockbox.wav"
            emu.record_audio_wav(wav_mp3, seconds=0.8)
            hz_mp3, peak_mp3, diag_mp3 = _measure_tone_hz(wav_mp3, 48000)
            self.assertGreater(peak_mp3, 2500, f"Rockbox MP3 too quiet (peak={peak_mp3}, diag={diag_mp3}, pi={pi_mp3_rb})")
            self.assertAlmostEqual(hz_mp3, 440.0, delta=440.0 * 0.04, msg=f"Rockbox MP3 wrong pitch: {hz_mp3} ({diag_mp3})")
            emu.key_tap("STOP", hold_ms=250)
            time.sleep(0.5)
            emu.key_tap("F1", hold_ms=250)  # Return to browser list
            time.sleep(0.5)

            # Confirm 13_wma_44k.wma STILL uses stock DSP even when MP3 Decoder == Rockbox!
            emu.key_tap("DOWN", hold_ms=150)
            time.sleep(0.3)
            emu.key_tap("OK", hold_ms=250)
            time.sleep(0.6)
            pi_wma = _paced_shell(emu, "fmode playinfo", wait_s=0.5)
            self.assertIn("backend=dsp", pi_wma, f"WMA must ALWAYS stay on stock DSP: {pi_wma}")
            emu.key_tap("STOP", hold_ms=250)
            time.sleep(0.6)
        finally:
            emu.close(terminate=True)

    def test_04_playback_hold_left_right_seeking(self):
        """Verify hold LEFT/RIGHT seeking in Folder Mode playback:
        - Short tap RIGHT/LEFT preserves CD-player next/restart/prev track switching.
        - Hold RIGHT/LEFT while playing performs live audible cue/review (pitch & pos_ms verify).
        - Hold RIGHT past end advances to next track at 0:00; hold LEFT past 0:00 rewinds to end of previous track.
        - Hold LEFT at start of first track clamps at 0:00 without wrapping.
        - Hold RIGHT/LEFT while paused silently scrubs and commits seek on release.
        - Works across WAV, FLAC, Ogg Vorbis, Opus, M4A AAC, Rockbox MP3, and DSP MP3.
        """
        td = Path(self._tmp.name)
        sd_seek = td / "sd_seek.img"
        fixtures = sd_builder.make_seek_test_fixtures(half_dur_s=8.0)  # 16s two-tone tracks (0..8s lo, 8..16s hi)
        sd_builder.build_sd_image(sd_seek, size_mib=64, files=fixtures)

        def _parse_playinfo(txt: str) -> dict[str, str]:
            kv: dict[str, str] = {}
            for m in re.finditer(r"(\w+)=([^\s]+)", txt):
                kv[m.group(1)] = m.group(2)
            return kv

        def _hold_key(emu_obj: DM5Emulator, key: str, hold_s: float) -> None:
            emu_obj.key_event(key, True)
            time.sleep(hold_s)
            emu_obj.key_event(key, False)

        emu = DM5Emulator(qmp_port=self.qmp_port + 30, uart_port=self.uart_port + 30, ctl_port=self.ctl_port + 30)
        try:
            emu.launch(
                fw_path=self.mod_fw,
                emmc_path=self.emmc_img,
                sd_path=sd_seek,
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
            self.assertIn("110920-FM", banner)
            time.sleep(1.5)

            # Advance through first-boot wizards to Main Menu
            deadline = time.monotonic() + 45.0
            st_txt = ""
            while time.monotonic() < deadline:
                st_txt = _paced_shell(emu, "fmode status", wait_s=0.6)
                if "home=1" in st_txt:
                    break
                emu.key_tap("OK", hold_ms=250)
                time.sleep(1.8)
            self.assertIn("home=1", st_txt)
            self.assertIn("sd_det=1", st_txt)

            # Enter Folder Mode -> SD Card (D:) -> SeekTest/
            time.sleep(1.0)
            emu.key_tap("UP", hold_ms=200)  # 0 -> 7 (Folder Mode)
            time.sleep(0.6)
            emu.key_tap("OK", hold_ms=250)
            time.sleep(1.0)
            emu.key_tap("DOWN", hold_ms=200)  # SD Card (D:)
            time.sleep(0.5)
            emu.key_tap("OK", hold_ms=250)
            time.sleep(1.0)

            ui_d = _paced_shell(emu, "fmode ui", wait_s=0.8)
            m_st = re.search(r"\[(\d+)\][*\s]+SeekTest", ui_d)
            self.assertIsNotNone(m_st, f"SeekTest missing from D: listing:\n{ui_d}")
            for _ in range(int(m_st.group(1))):
                emu.key_tap("DOWN", hold_ms=150)
                time.sleep(0.25)
            emu.key_tap("OK", hold_ms=250)  # Enter D:/SeekTest
            time.sleep(1.0)

            # Start Track 0: 01_wav_44k.wav (0..8s = 440 Hz, 8..16s = 880 Hz)
            _drain_all_audio(emu)
            emu.key_tap("OK", hold_ms=250)
            time.sleep(0.7)
            pi0 = _parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.5))
            self.assertEqual(pi0.get("codec"), "WAV", f"Expected Track 0 WAV: {pi0}")
            self.assertGreaterEqual(int(pi0.get("dur_ms", "0")), 15500, f"Expected ~16s dur_ms: {pi0}")
            _drain_all_audio(emu)
            hz0, pk0, d0 = _measure_tone_hz(
                Path(emu.record_audio_wav(td / "seek_01_start.wav", seconds=0.6)["path"]), 44100
            )
            self.assertGreater(pk0, 2500, d0)
            self.assertAlmostEqual(hz0, 440.0, delta=25.0, msg=f"Start of WAV should be 440 Hz: {hz0} ({d0})")

            # 1) Hold RIGHT ~2.0s -> jumps forward (~8-10s) into 880 Hz second half!
            _hold_key(emu, "RIGHT", 2.0)
            time.sleep(0.45)
            pi_ff = _parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.5))
            self.assertEqual(pi_ff.get("codec"), "WAV", f"Should still be on Track 0 WAV: {pi_ff}")
            self.assertGreaterEqual(int(pi_ff.get("pos_ms", "0")), 8000, f"Expected pos_ms >= 8000 after FF: {pi_ff}")
            _drain_all_audio(emu)
            hz_ff, pk_ff, d_ff = _measure_tone_hz(
                Path(emu.record_audio_wav(td / "seek_02_ff.wav", seconds=0.6)["path"]), 44100
            )
            self.assertGreater(pk_ff, 2500, d_ff)
            self.assertAlmostEqual(hz_ff, 880.0, delta=40.0, msg=f"After FF should hear 880 Hz: {hz_ff} ({d_ff}, {pi_ff})")

            # 2) Hold LEFT ~2.0s -> rewinds back into 440 Hz first half!
            _hold_key(emu, "LEFT", 2.0)
            time.sleep(0.45)
            pi_rew = _parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.5))
            self.assertEqual(pi_rew.get("codec"), "WAV", f"Should still be on Track 0 WAV: {pi_rew}")
            self.assertLess(int(pi_rew.get("pos_ms", "99999")), 7500, f"Expected pos_ms < 7500 after REW: {pi_rew}")
            _drain_all_audio(emu)
            hz_rew, pk_rew, d_rew = _measure_tone_hz(
                Path(emu.record_audio_wav(td / "seek_03_rew.wav", seconds=0.6)["path"]), 44100
            )
            self.assertGreater(pk_rew, 2500, d_rew)
            self.assertAlmostEqual(hz_rew, 440.0, delta=25.0, msg=f"After REW should hear 440 Hz: {hz_rew} ({d_rew}, {pi_rew})")

            # 3) Hold LEFT past 0:00 on Track 0 (first track) -> clamps at 0:00 without wrapping to Track 5!
            _hold_key(emu, "LEFT", 2.2)
            time.sleep(0.35)
            pi_clamp = _parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.5))
            self.assertEqual(pi_clamp.get("codec"), "WAV", f"First track REW must clamp, not wrap: {pi_clamp}")
            self.assertLess(int(pi_clamp.get("pos_ms", "99999")), 2500, f"Expected clamped near 0:00: {pi_clamp}")

            # 4) Short tap RIGHT (< 500 ms) -> skips directly to Track 1 (02_flac_48k.flac)!
            emu.key_tap("RIGHT", hold_ms=180)
            time.sleep(0.7)
            pi_t1 = _parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.5))
            self.assertEqual(pi_t1.get("codec"), "FLAC", f"Short tap RIGHT must switch to Track 1 FLAC: {pi_t1}")

            # 5) Hold LEFT past 0:00 on Track 1 (FLAC) -> CD-player cross-track rewind to END of Track 0 (WAV, 880 Hz)!
            _hold_key(emu, "LEFT", 1.35)
            time.sleep(0.45)
            pi_xrew = _parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.5))
            self.assertEqual(pi_xrew.get("codec"), "WAV", f"REW past 0:00 on Track 1 must enter Track 0 WAV: {pi_xrew}")
            self.assertGreaterEqual(int(pi_xrew.get("pos_ms", "0")), 8000, f"Cross-track REW must land near end of Track 0: {pi_xrew}")
            _drain_all_audio(emu)
            hz_xrew, pk_xrew, d_xrew = _measure_tone_hz(
                Path(emu.record_audio_wav(td / "seek_04_xrew_wav_tail.wav", seconds=0.6)["path"]), 44100
            )
            self.assertGreater(pk_xrew, 2500, d_xrew)
            self.assertAlmostEqual(hz_xrew, 880.0, delta=40.0, msg=f"Track 0 tail should be 880 Hz: {hz_xrew} ({d_xrew}, {pi_xrew})")

            # 6) Hold RIGHT past end of Track 0 (already in tail!) -> CD-player cross-track FF to start of Track 1 (FLAC, 523 Hz)!
            _hold_key(emu, "RIGHT", 2.0)
            time.sleep(0.55)
            pi_xff = _parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.5))
            self.assertEqual(pi_xff.get("codec"), "FLAC", f"FF past end of Track 0 must enter Track 1 FLAC: {pi_xff}")
            self.assertLess(int(pi_xff.get("pos_ms", "99999")), 7500, f"Cross-track FF should enter start of Track 1: {pi_xff}")
            _drain_all_audio(emu)
            hz_xff, pk_xff, d_xff = _measure_tone_hz(
                Path(emu.record_audio_wav(td / "seek_05_xff_flac_head.wav", seconds=0.6)["path"]), 48000
            )
            self.assertGreater(pk_xff, 2500, d_xff)
            self.assertAlmostEqual(hz_xff, 523.0, delta=30.0, msg=f"Track 1 head should be 523 Hz: {hz_xff} ({d_xff}, {pi_xff})")

            # 7) Paused silent scrub on Track 1 (FLAC): Pause -> Hold RIGHT into 1046 Hz half -> Resume -> verify 1046 Hz!
            emu.key_tap("OK", hold_ms=200)  # Pause
            time.sleep(0.4)
            self.assertEqual(_parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.4)).get("paused"), "1")
            _hold_key(emu, "RIGHT", 1.15)  # ~0.65s past 500ms hold = ~6-7 scrub steps * 1s (+ ~3s already played -> ~9-10s)
            time.sleep(0.4)
            pi_pff = _parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.5))
            self.assertEqual(pi_pff.get("paused"), "1", f"Must stay paused after paused scrub: {pi_pff}")
            self.assertEqual(pi_pff.get("codec"), "FLAC", f"Should stay on Track 1 FLAC: {pi_pff}")
            self.assertGreaterEqual(int(pi_pff.get("pos_ms", "0")), 8000, f"Paused scrub must advance pos_ms >= 8000: {pi_pff}")

            emu.key_tap("OK", hold_ms=200)  # Resume from scrubbed position!
            time.sleep(0.45)
            _drain_all_audio(emu)
            hz_pres, pk_pres, d_pres = _measure_tone_hz(
                Path(emu.record_audio_wav(td / "seek_06_paused_resume_flac.wav", seconds=0.6)["path"]), 48000
            )
            self.assertGreater(pk_pres, 2500, d_pres)
            self.assertAlmostEqual(hz_pres, 1046.0, delta=50.0, msg=f"Resumed FLAC should hear 1046 Hz: {hz_pres} ({d_pres}, {pi_pff})")

            # 8) Multi-format seek sweep across Ogg Vorbis, Opus, M4A AAC, and Rockbox MP3
            _paced_shell(emu, "fmode mp3dec rockbox", wait_s=0.4)
            codec_sweep = [
                ("Ogg", 44100, 587.0, 1175.0),
                ("Opus", 48000, 659.0, 1318.0),
                ("AAC", 44100, 698.0, 1397.0),
                ("MP3", 48000, 440.0, 880.0),
            ]
            for exp_codec, hw_sr, f_lo, f_hi in codec_sweep:
                emu.key_tap("RIGHT", hold_ms=180)
                time.sleep(0.75)
                pi_s = _parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.5))
                self.assertIn(exp_codec, pi_s.get("codec", ""), f"Expected {exp_codec}, got {pi_s}")
                _hold_key(emu, "RIGHT", 2.0)
                time.sleep(0.5)
                pi_f = _parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.5))
                self.assertIn(exp_codec, pi_f.get("codec", ""), f"Still {exp_codec} after FF: {pi_f}")
                self.assertGreaterEqual(int(pi_f.get("pos_ms", "0")), 8000, f"{exp_codec} FF pos_ms < 8000: {pi_f}")
                _drain_all_audio(emu)
                hz_f, pk_f, d_f = _measure_tone_hz(
                    Path(emu.record_audio_wav(td / f"seek_{exp_codec}_ff.wav", seconds=0.6)["path"]), hw_sr
                )
                self.assertGreater(pk_f, 2500, f"{exp_codec} FF audio too quiet: {d_f} {pi_f}")
                self.assertAlmostEqual(hz_f, f_hi, delta=f_hi * 0.06, msg=f"{exp_codec} FF pitch: {hz_f} vs {f_hi} ({d_f})")

                _hold_key(emu, "LEFT", 2.0)
                time.sleep(0.5)
                pi_b = _parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.5))
                self.assertIn(exp_codec, pi_b.get("codec", ""), f"Still {exp_codec} after REW: {pi_b}")
                self.assertLess(int(pi_b.get("pos_ms", "99999")), 7600, f"{exp_codec} REW pos_ms >= 7600: {pi_b}")
                _drain_all_audio(emu)
                hz_b, pk_b, d_b = _measure_tone_hz(
                    Path(emu.record_audio_wav(td / f"seek_{exp_codec}_rew.wav", seconds=0.6)["path"]), hw_sr
                )
                self.assertGreater(pk_b, 2500, f"{exp_codec} REW audio too quiet: {d_b} {pi_b}")
                self.assertAlmostEqual(hz_b, f_lo, delta=f_lo * 0.06, msg=f"{exp_codec} REW pitch: {hz_b} vs {f_lo} ({d_b})")

            # 9) Verify DSP MP3 seek (AudCtrlSetPosition) on the same 06_mp3_48k.mp3 track
            emu.key_tap("STOP", hold_ms=200)
            time.sleep(0.5)
            _paced_shell(emu, "fmode mp3dec dsp", wait_s=0.4)
            emu.key_tap("OK", hold_ms=250)  # Restart 06_mp3_48k.mp3 on DSP backend
            time.sleep(0.6)
            pi_dsp0 = _parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.5))
            self.assertEqual(pi_dsp0.get("backend"), "dsp", f"Expected DSP MP3: {pi_dsp0}")
            self.assertGreaterEqual(int(pi_dsp0.get("dur_ms", "0")), 15000, f"Expected DSP MP3 dur_ms: {pi_dsp0}")
            _hold_key(emu, "RIGHT", 1.7)
            time.sleep(0.5)
            pi_dsp_ff = _parse_playinfo(_paced_shell(emu, "fmode playinfo", wait_s=0.5))
            self.assertEqual(pi_dsp_ff.get("backend"), "dsp")
            self.assertEqual(pi_dsp_ff.get("active"), "1", f"DSP MP3 should stay active after seek: {pi_dsp_ff}")
            emu.key_tap("STOP", hold_ms=200)
            time.sleep(0.5)
        finally:
            emu.close(terminate=True)


if __name__ == "__main__":
    unittest.main()
