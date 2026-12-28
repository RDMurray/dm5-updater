#!/usr/bin/env python3
"""
End-to-end verification tests for the Olympus DM-5 full-system emulator.

Verifies:
  1. Unmodified DM-5 v1.51 firmware boots under QEMU olympus-dm5 with ARMv6 MMU,
     mounts virtual eMMC B:/system & C:/, prints live banner on UART0, and answers
     interactive uITRON shell commands (`tsk`).
  2. Live 240x320 LCD renders non-blank graphics (Clock Setup -> Voice Guidance -> Main Menu)
     and transitions cleanly on hardware GPIO keypad button presses (`OK`).
  3. Real-time PCM0 audio DMA produces non-silent 44.1 kHz stereo audio.
  4. `dm5ctl` CLI commands (`start --detach`, `status`, `regs`, `key`, `screen`,
     `audio`, `shell`, `mmio`, `stop`) return valid JSON and exit code 0.
  5. `dm5-ui` keymap and Windows `WinMMPlayer` initialize cleanly.
"""

from __future__ import annotations

import json
import math
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import wave
from pathlib import Path

from PIL import Image

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "emulator" / "control"))
sys.path.insert(0, str(REPO_ROOT / "emulator" / "ui"))

import dm5_ui  # noqa: E402
from win_audio import WinMMPlayer  # noqa: E402

FW_V151 = REPO_ROOT / "agent-trees/run-DM5-F/downloads/v151_extracted/st1_extracted/res251.bin"
EMMC_V151 = REPO_ROOT / "build/emmc_v151.img"
DM5CTL = REPO_ROOT / "emulator/control/dm5ctl.py"


class TestDM5UiUnit(unittest.TestCase):
    def test_keymap_and_audio_player_init(self):
        km = dm5_ui.load_keymap()
        self.assertIn("keys", km)
        self.assertEqual(km["keys"]["Return"], "OK")
        self.assertEqual(km["keys"]["Up"], "UP")
        self.assertIn("switches", km)

        player = WinMMPlayer(sample_rate=44100, channels=2)
        try:
            player.muted = True
            player.write(b"\x00" * 256)
        finally:
            player.close()


class TestDM5FullSystemEndToEnd(unittest.TestCase):
    """Live QEMU session driven entirely through the public `dm5ctl` CLI."""

    qmp_port = 4644
    uart_port = 4645
    ctl_port = 4646

    @classmethod
    def _run_ctl(cls, *args: str, timeout: float = 45.0) -> dict:
        cmd = [
            sys.executable,
            str(DM5CTL),
            "--qmp-port", str(cls.qmp_port),
            "--uart-port", str(cls.uart_port),
            "--ctl-port", str(cls.ctl_port),
            "--json",
            *args,
        ]
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        if res.returncode != 0:
            raise AssertionError(f"dm5ctl {' '.join(args)} failed (rc={res.returncode}): {res.stderr}\n{res.stdout}")
        return json.loads(res.stdout)

    @classmethod
    def setUpClass(cls):
        if not FW_V151.exists() or not EMMC_V151.exists():
            raise unittest.SkipTest("v1.51 firmware or build/emmc_v151.img not available")
        start_info = cls._run_ctl("start", "--detach", "--fw", str(FW_V151), "--emmc", str(EMMC_V151))
        assert start_info.get("ok"), f"start failed: {start_info}"
        # Wait 2s then capture live boot chime audio during seconds 2..7
        time.sleep(2.0)
        with tempfile.TemporaryDirectory() as td:
            cls.boot_audio = cls._run_ctl("audio", "record", str(Path(td) / "boot.wav"), "--seconds", "5.0")
        # Allow GEAL + first-boot DTBase init on C:/ + "Time & Date" TTS prompt to settle
        time.sleep(8.5)

    @classmethod
    def tearDownClass(cls):
        try:
            cls._run_ctl("stop", timeout=10.0)
        except Exception:
            pass

    def test_01_boot_mmu_regs_and_shell(self):
        st = self._run_ctl("status")
        self.assertTrue(st["ok"])
        self.assertTrue(st["mmu"])
        self.assertTrue(st["lcd_enabled"])
        self.assertGreater(st["ticks"], 1000)
        self.assertGreater(st["dsp_cmds"], 10)

        regs = self._run_ctl("regs")
        self.assertTrue(regs["ok"])
        self.assertEqual(len(regs["r"]), 16)

        sh = self._run_ctl("shell", "tsk", "--wait", "3.0")
        self.assertTrue(sh["ok"])
        self.assertIn("USRAPP", sh["output"])
        self.assertIn("KEYCNT", sh["output"])
        self.assertIn("TTSCNT", sh["output"])

        mmio = self._run_ctl("mmio", "--unique")
        self.assertTrue(mmio["ok"])
        self.assertGreater(len(mmio["events"]), 100)

    def test_02_audio_output_non_silent(self):
        self.assertTrue(self.boot_audio["ok"])
        self.assertGreater(self.boot_audio["bytes"], 16000)
        self.assertGreater(self.boot_audio["peak"], 500)
        self.assertGreater(self.boot_audio["rms"], 100.0)

        astats = self._run_ctl("audio", "stats")
        self.assertTrue(astats["ok"])
        self.assertGreater(astats["total_bytes"], 100000)

    def test_03_lcd_and_button_navigation(self):
        with tempfile.TemporaryDirectory() as td:
            p0 = Path(td) / "s0.png"
            p2 = Path(td) / "s2.png"
            s0 = self._run_ctl("screen", "save", str(p0))
            self.assertTrue(s0["ok"])
            self.assertTrue(p0.exists())

            img0 = Image.open(p0).convert("RGBA")
            self.assertEqual(img0.size, (240, 320))
            b0 = img0.tobytes()
            nz0 = sum(1 for i in range(0, len(b0), 4) if b0[i] or b0[i + 1] or b0[i + 2])
            self.assertGreater(nz0, 500, "Initial DM-5 LCD screen must not be blank")

            # Advance from Clock Setup -> Voice Guidance -> Main Menu via OK taps
            seq = self._run_ctl("key", "seq", "OK,OK", "--ms", "250", "--gap-ms", "2000")
            self.assertTrue(seq["ok"])
            time.sleep(2.5)

            s2 = self._run_ctl("screen", "save", str(p2))
            self.assertTrue(s2["ok"])
            b2 = Image.open(p2).convert("RGBA").tobytes()
            diff = sum(1 for a, b in zip(b0, b2) if a != b)
            self.assertGreater(diff, 10000, "Pressing OK twice must navigate into the DM-5 Main Menu")

    def test_04_tts_speech_quality(self):
        """Verify Nuance TTS Voice Guidance speech via OMX.NEC.EL.SRC is clean speech, not noise."""
        st_before = self._run_ctl("status")
        with tempfile.TemporaryDirectory() as td:
            wav_path = Path(td) / "speech.wav"
            # Drain any backlog, then press DOWN on Main Menu (speaks "ミュージック")
            self._run_ctl("audio", "record", str(Path(td) / "flush.wav"), "--seconds", "0.3")
            tap = self._run_ctl("key", "tap", "DOWN", "--ms", "200")
            self.assertTrue(tap["ok"])
            rec = self._run_ctl("audio", "record", str(wav_path), "--seconds", "4.5")
            self.assertTrue(rec["ok"])

            st_after = self._run_ctl("status")
            self.assertGreater(
                st_after["dsp_cmds"] - st_before["dsp_cmds"],
                15,
                "Voice Guidance TTS must invoke SPXK701 OMX.NEC.EL.SRC resampling",
            )

            with wave.open(str(wav_path), "rb") as wf:
                sr = wf.getframerate()
                ch = wf.getnchannels()
                raw = wf.readframes(wf.getnframes())

            self.assertEqual(sr, 44100)
            self.assertEqual(ch, 2)
            self.assertEqual(len(raw) % 4, 0)

            s16 = struct.unpack(f"<{len(raw)//2}h", raw)
            left = s16[0::2]
            nz = [i for i, x in enumerate(left) if abs(x) > 16]
            self.assertGreater(len(nz), int(sr * 0.3), "Expected >=0.3s of synthesized speech")

            active = left[nz[0] : nz[-1] + 1]
            rms = math.sqrt(sum(x * x for x in active) / len(active))
            peak = max(abs(x) for x in active)
            self.assertGreater(rms, 150.0)
            self.assertGreater(peak, 500)

            # Frame-alignment check: shift-0 smoothness must strongly beat 1-byte shifted static
            ma0 = sum(abs(x) for x in active) / len(active)
            dr0 = (sum(abs(active[i + 1] - active[i]) for i in range(len(active) - 1)) / max(1, len(active) - 1)) / ma0
            sh1_raw = raw[1 : len(raw) - ((len(raw) - 1) % 4)]
            sh1_l = struct.unpack(f"<{len(sh1_raw)//2}h", sh1_raw)[0::2][nz[0] : min(len(sh1_raw) // 4, nz[-1] + 1)]
            ma1 = sum(abs(x) for x in sh1_l) / max(1, len(sh1_l))
            dr1 = (sum(abs(sh1_l[i + 1] - sh1_l[i]) for i in range(len(sh1_l) - 1)) / max(1, len(sh1_l) - 1)) / max(1e-6, ma1)
            self.assertLess(dr0, 0.25, f"Speech waveform too jagged (noise?): dr0={dr0:.4f}")
            self.assertLess(dr0, dr1 * 0.45, f"PCM appears byte-misaligned: dr0={dr0:.4f} vs dr1={dr1:.4f}")

            # Spectral check on loudest 512-sample frame (DC-removed):
            # 16 kHz wideband TTS concentrates >95% energy in 50-8000 Hz and <2% above 10 kHz
            n = 512
            best_off = max(range(0, max(1, len(active) - n), n // 2), key=lambda o: sum(x * x for x in active[o : o + n]))
            seg = active[best_off : best_off + n]
            mean_seg = sum(seg) / n
            win = [(seg[i] - mean_seg) * (0.5 - 0.5 * math.cos(2 * math.pi * i / (n - 1))) for i in range(n)]
            e_speech = e_nyq = e_tot = 0.0
            for k in range(1, n // 2):
                freq = k * sr / n
                ang = 2.0 * math.pi * k / n
                re = sum(win[i] * math.cos(ang * i) for i in range(n))
                im = -sum(win[i] * math.sin(ang * i) for i in range(n))
                p = re * re + im * im
                e_tot += p
                if 50.0 <= freq <= 8000.0:
                    e_speech += p
                elif freq > 10000.0:
                    e_nyq += p
            self.assertGreater(e_speech / max(1e-9, e_tot), 0.95, "Audio spectrum not wideband speech-like")
            self.assertLess(e_nyq / max(1e-9, e_tot), 0.02, "Excess high-frequency noise detected")


if __name__ == "__main__":
    unittest.main()
