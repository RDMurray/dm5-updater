#!/usr/bin/env python3
"""
Zero-dependency real-time 16-bit PCM audio output for Windows via winmm.dll.

Uses waveOutOpen / waveOutPrepareHeader / waveOutWrite with a small pool of
reusable buffers so live PCM chunks from the DM-5 emulator play smoothly with
low latency and no external Python packages (no pyaudio/sounddevice needed).
"""

from __future__ import annotations

import ctypes
import os
import threading
import time
from typing import List, Optional

WAVE_FORMAT_PCM = 1
WAVE_MAPPER = 0xFFFFFFFF
WHDR_DONE = 0x00000001
WHDR_PREPARED = 0x00000002


class _WAVEFORMATEX(ctypes.Structure):
    _fields_ = [
        ("wFormatTag", ctypes.c_ushort),
        ("nChannels", ctypes.c_ushort),
        ("nSamplesPerSec", ctypes.c_uint32),
        ("nAvgBytesPerSec", ctypes.c_uint32),
        ("nBlockAlign", ctypes.c_ushort),
        ("wBitsPerSample", ctypes.c_ushort),
        ("cbSize", ctypes.c_ushort),
    ]


class _WAVEHDR(ctypes.Structure):
    _fields_ = [
        ("lpData", ctypes.c_void_p),
        ("dwBufferLength", ctypes.c_uint32),
        ("dwBytesRecorded", ctypes.c_uint32),
        ("dwUser", ctypes.c_void_p),
        ("dwFlags", ctypes.c_uint32),
        ("dwLoops", ctypes.c_uint32),
        ("lpNext", ctypes.c_void_p),
        ("reserved", ctypes.c_void_p),
    ]


class WinMMPlayer:
    """Real-time streaming PCM player backed by Windows winmm.dll."""

    def __init__(self, sample_rate: int = 44100, channels: int = 2, max_queued: int = 128):
        self.sample_rate = sample_rate
        self.channels = channels
        self.max_queued = max_queued
        self.muted = False
        self.volume = 0.85
        self._lock = threading.Lock()
        self._hwo = ctypes.c_void_p()
        self._opened = False
        self._winmm = None
        self._inflight: List[tuple[_WAVEHDR, ctypes.Array]] = []
        self._pending = bytearray()
        self._last_write_t = 0.0
        # ~140ms pre-buffer (3 x 8 KiB chunks) on cold start gives solid jitter
        # immunity against TTS CPU bursts and Windows/WSL2 scheduling hiccups.
        self._chunk_bytes = max(8192, self.channels * 2 * 1024)
        self._prebuf_bytes = self._chunk_bytes * 3
        self._min_chunk_bytes = self._chunk_bytes

        if os.name == "nt":
            try:
                self._init_winmm()
            except Exception:
                self._opened = False

    def _init_winmm(self) -> None:
        winmm = ctypes.windll.winmm
        winmm.waveOutOpen.argtypes = [
            ctypes.POINTER(ctypes.c_void_p),
            ctypes.c_uint32,
            ctypes.POINTER(_WAVEFORMATEX),
            ctypes.c_void_p,
            ctypes.c_void_p,
            ctypes.c_uint32,
        ]
        winmm.waveOutOpen.restype = ctypes.c_uint32
        winmm.waveOutPrepareHeader.argtypes = [ctypes.c_void_p, ctypes.POINTER(_WAVEHDR), ctypes.c_uint32]
        winmm.waveOutPrepareHeader.restype = ctypes.c_uint32
        winmm.waveOutUnprepareHeader.argtypes = [ctypes.c_void_p, ctypes.POINTER(_WAVEHDR), ctypes.c_uint32]
        winmm.waveOutUnprepareHeader.restype = ctypes.c_uint32
        winmm.waveOutWrite.argtypes = [ctypes.c_void_p, ctypes.POINTER(_WAVEHDR), ctypes.c_uint32]
        winmm.waveOutWrite.restype = ctypes.c_uint32
        winmm.waveOutReset.argtypes = [ctypes.c_void_p]
        winmm.waveOutReset.restype = ctypes.c_uint32
        winmm.waveOutClose.argtypes = [ctypes.c_void_p]
        winmm.waveOutClose.restype = ctypes.c_uint32
        winmm.waveOutSetVolume.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
        winmm.waveOutSetVolume.restype = ctypes.c_uint32

        block_align = self.channels * 2
        fmt = _WAVEFORMATEX(
            wFormatTag=WAVE_FORMAT_PCM,
            nChannels=self.channels,
            nSamplesPerSec=self.sample_rate,
            nAvgBytesPerSec=self.sample_rate * block_align,
            nBlockAlign=block_align,
            wBitsPerSample=16,
            cbSize=0,
        )
        rc = winmm.waveOutOpen(
            ctypes.byref(self._hwo),
            WAVE_MAPPER,
            ctypes.byref(fmt),
            None,
            None,
            0,
        )
        if rc == 0:
            self._winmm = winmm
            self._opened = True
            self._apply_volume_locked()

    def _apply_volume_locked(self) -> None:
        if not self._opened or self._winmm is None:
            return
        vol16 = int(max(0.0, min(1.0, self.volume)) * 0xFFFF)
        self._winmm.waveOutSetVolume(self._hwo, (vol16 << 16) | vol16)

    def set_volume(self, vol: float) -> None:
        with self._lock:
            self.volume = max(0.0, min(1.0, float(vol)))
            self._apply_volume_locked()

    @property
    def available(self) -> bool:
        return self._opened

    def _reap_locked(self) -> None:
        if not self._opened or self._winmm is None:
            return
        remaining: List[tuple[_WAVEHDR, ctypes.Array]] = []
        for hdr, buf in self._inflight:
            if hdr.dwFlags & WHDR_DONE:
                if hdr.dwFlags & WHDR_PREPARED:
                    self._winmm.waveOutUnprepareHeader(
                        self._hwo, ctypes.byref(hdr), ctypes.sizeof(_WAVEHDR)
                    )
            else:
                remaining.append((hdr, buf))
        self._inflight = remaining

    def _submit_chunk_locked(self, data: bytes) -> None:
        buf = ctypes.create_string_buffer(data, len(data))
        hdr = _WAVEHDR()
        hdr.lpData = ctypes.cast(buf, ctypes.c_void_p)
        hdr.dwBufferLength = len(data)

        if self._winmm.waveOutPrepareHeader(self._hwo, ctypes.byref(hdr), ctypes.sizeof(_WAVEHDR)) != 0:
            return
        if self._winmm.waveOutWrite(self._hwo, ctypes.byref(hdr), ctypes.sizeof(_WAVEHDR)) != 0:
            self._winmm.waveOutUnprepareHeader(self._hwo, ctypes.byref(hdr), ctypes.sizeof(_WAVEHDR))
            return
        self._inflight.append((hdr, buf))

    def _submit_pending_locked(self, flush_all: bool = False) -> None:
        if not self._opened or self._winmm is None or self.muted or not self._pending:
            return
        self._reap_locked()
        if len(self._inflight) >= self.max_queued:
            self._pending.clear()
            return
        block_align = max(2, self.channels * 2)
        while len(self._pending) >= self._chunk_bytes and len(self._inflight) < self.max_queued:
            data = bytes(self._pending[: self._chunk_bytes])
            del self._pending[: self._chunk_bytes]
            self._submit_chunk_locked(data)
        if flush_all and self._pending and len(self._inflight) < self.max_queued:
            usable = len(self._pending) - (len(self._pending) % block_align)
            if usable > 0:
                data = bytes(self._pending[:usable])
                del self._pending[:usable]
                self._submit_chunk_locked(data)

    def write(self, pcm_bytes: bytes, sample_rate: Optional[int] = None, channels: Optional[int] = None) -> None:
        if not pcm_bytes:
            return
        with self._lock:
            if (
                sample_rate
                and channels
                and (sample_rate != self.sample_rate or channels != self.channels)
            ):
                self._close_locked()
                self.sample_rate = sample_rate
                self.channels = channels
                self._chunk_bytes = max(8192, self.channels * 2 * 1024)
                self._prebuf_bytes = self._chunk_bytes * 3
                self._min_chunk_bytes = self._chunk_bytes
                if os.name == "nt":
                    try:
                        self._init_winmm()
                    except Exception:
                        self._opened = False

            if not self._opened or self._winmm is None or self.muted:
                self._pending.clear()
                return

            self._reap_locked()
            if len(self._inflight) >= self.max_queued:
                return

            block_align = max(2, self.channels * 2)
            usable = len(pcm_bytes) - (len(pcm_bytes) % block_align)
            if usable <= 0:
                return
            self._pending.extend(pcm_bytes[:usable])
            self._last_write_t = time.monotonic()

            if len(self._inflight) == 0:
                if len(self._pending) < self._prebuf_bytes:
                    return
                self._submit_pending_locked(flush_all=False)
                return

            if len(self._pending) >= self._min_chunk_bytes:
                self._submit_pending_locked(flush_all=False)
            elif len(self._inflight) <= 2 and len(self._pending) >= 4096:
                self._submit_pending_locked(flush_all=True)

    def flush_if_stale(self, stale_s: float = 0.045) -> None:
        """Flush any buffered tail PCM once no new bytes have arrived for stale_s."""
        with self._lock:
            if not self._pending:
                self._reap_locked()
                return
            if time.monotonic() - self._last_write_t >= stale_s:
                self._submit_pending_locked(flush_all=True)

    def flush(self) -> None:
        """Immediately flush all pending PCM bytes to the audio device."""
        with self._lock:
            self._submit_pending_locked(flush_all=True)

    def _close_locked(self) -> None:
        if not self._opened or self._winmm is None:
            return
        try:
            self._winmm.waveOutReset(self._hwo)
            for hdr, _ in self._inflight:
                if hdr.dwFlags & WHDR_PREPARED:
                    self._winmm.waveOutUnprepareHeader(
                        self._hwo, ctypes.byref(hdr), ctypes.sizeof(_WAVEHDR)
                    )
            self._inflight.clear()
            self._winmm.waveOutClose(self._hwo)
        except Exception:
            pass
        self._opened = False

    def close(self) -> None:
        with self._lock:
            self._close_locked()
