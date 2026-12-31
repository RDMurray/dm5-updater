#!/usr/bin/env python3
"""
Build a deterministic FAT32 virtual microSD card image (`D:`) for Olympus DM-5 QEMU tests.

Creates an MBR disk with a single FAT32 LBA primary partition (type 0x0C) starting at
sector 2048 (1 MiB alignment), populated with optional custom folders/files or default
nested folders & sample WAV audio files for Folder Mode testing.
"""

from __future__ import annotations

import argparse
import io
import math
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path
from typing import Dict, Optional

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from build_emmc_image import Fat32Partition, SECTOR_SIZE  # noqa: E402


def make_test_wav(duration_s: float = 0.5, freq_hz: float = 440.0, sr: int = 16000) -> bytes:
    """Generate a valid small 16-bit mono PCM WAV file in memory."""
    buf = io.BytesIO()
    n_samples = int(duration_s * sr)
    with wave.open(buf, "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        frames = bytearray()
        for i in range(n_samples):
            val = int(12000 * math.sin(2.0 * math.pi * freq_hz * i / sr))
            frames.extend(struct.pack("<h", val))
        wf.writeframes(bytes(frames))
    return buf.getvalue()


def _ffmpeg_sine(
    ffmpeg_bin: str,
    tmp_dir: Path,
    filename: str,
    freq_hz: float,
    sr: int,
    channels: int,
    duration_s: float,
    extra_args: list[str],
) -> bytes:
    out_file = tmp_dir / filename
    cmd = [
        ffmpeg_bin,
        "-hide_banner",
        "-loglevel",
        "error",
        "-y",
        "-f",
        "lavfi",
        "-i",
        f"sine=frequency={freq_hz}:sample_rate={sr}:duration={duration_s}",
        "-ac",
        str(channels),
        "-af",
        "volume=4.0",
        *extra_args,
        str(out_file),
    ]
    subprocess.run(cmd, check=True)
    return out_file.read_bytes()


def make_multiformat_fixtures(duration_s: float = 2.5) -> Dict[str, bytes]:
    """Generate real encoded fixtures across all supported Folder Mode audio formats via ffmpeg."""
    ffmpeg_bin = shutil.which("ffmpeg")
    if not ffmpeg_bin:
        raise RuntimeError("ffmpeg is required on PATH to generate multi-format audio fixtures")

    specs = [
        ("01_wav_44k16.wav",    440.0, 44100, 2, ["-c:a", "pcm_s16le"]),
        ("02_wav_48k24.wav",    523.0, 48000, 2, ["-c:a", "pcm_s24le"]),
        ("03_wav_96k24.wav",    659.0, 96000, 2, ["-c:a", "pcm_s24le"]),
        ("04_wav_22k_mono.wav", 587.0, 22050, 1, ["-c:a", "pcm_s16le"]),
        ("05_aiff_48k24.aiff",  784.0, 48000, 2, ["-c:a", "pcm_s24be"]),
        ("06_flac_48k24.flac",  494.0, 48000, 2, ["-c:a", "flac", "-sample_fmt", "s32", "-bits_per_raw_sample", "24"]),
        ("07_vorbis_44k.ogg",   554.0, 44100, 2, ["-c:a", "libvorbis", "-q:a", "4"]),
        ("08_opus_48k.opus",    622.0, 48000, 2, ["-c:a", "libopus", "-b:a", "96k"]),
        ("09_aac_44k.m4a",      698.0, 44100, 2, ["-c:a", "aac", "-b:a", "128k", "-movflags", "+faststart"]),
        ("10_alac_48k.m4a",     740.0, 48000, 2, ["-c:a", "alac", "-movflags", "+faststart"]),
        ("11_wavpack_48k24.wv", 830.0, 48000, 2, ["-c:a", "wavpack", "-sample_fmt", "s32p", "-bits_per_raw_sample", "24"]),
        ("12_mp3_48k.mp3",      440.0, 48000, 2, ["-c:a", "libmp3lame", "-b:a", "128k"]),
        ("13_wma_44k.wma",      523.0, 44100, 2, ["-c:a", "wmav2", "-b:a", "128k"]),
        ("14_aac_44k.aac",      880.0, 44100, 2, ["-c:a", "aac", "-b:a", "128k", "-f", "adts"]),
    ]

    out: Dict[str, bytes] = {}
    with tempfile.TemporaryDirectory() as td:
        td_path = Path(td)
        for fname, freq, sr, ch, args in specs:
            out[f"TestAudio/{fname}"] = _ffmpeg_sine(ffmpeg_bin, td_path, fname, freq, sr, ch, duration_s, args)
    return out


def _ffmpeg_two_tone(
    ffmpeg_bin: str,
    tmp_dir: Path,
    filename: str,
    freq1_hz: float,
    freq2_hz: float,
    sr: int,
    channels: int,
    half_dur_s: float,
    extra_args: list[str],
) -> bytes:
    out_file = tmp_dir / filename
    cmd = [
        ffmpeg_bin,
        "-hide_banner",
        "-loglevel",
        "error",
        "-y",
        "-f",
        "lavfi",
        "-i",
        f"sine=frequency={freq1_hz}:sample_rate={sr}:duration={half_dur_s}",
        "-f",
        "lavfi",
        "-i",
        f"sine=frequency={freq2_hz}:sample_rate={sr}:duration={half_dur_s}",
        "-filter_complex",
        "[0:a][1:a]concat=n=2:v=0:a=1,volume=4.0[out]",
        "-map",
        "[out]",
        "-ac",
        str(channels),
        *extra_args,
        str(out_file),
    ]
    subprocess.run(cmd, check=True)
    return out_file.read_bytes()


def make_seek_test_fixtures(half_dur_s: float = 6.0) -> Dict[str, bytes]:
    """Generate two-tone audio tracks (0..half_dur=f1, half_dur..2*half_dur=f2) for seek E2E tests."""
    ffmpeg_bin = shutil.which("ffmpeg")
    if not ffmpeg_bin:
        raise RuntimeError("ffmpeg is required on PATH to generate seek test fixtures")

    specs = [
        ("01_wav_44k.wav",    440.0,  880.0, 44100, 2, ["-c:a", "pcm_s16le"]),
        ("02_flac_48k.flac",  523.0, 1046.0, 48000, 2, ["-c:a", "flac", "-sample_fmt", "s32", "-bits_per_raw_sample", "24"]),
        ("03_vorbis_44k.ogg", 587.0, 1175.0, 44100, 2, ["-c:a", "libvorbis", "-q:a", "4"]),
        ("04_opus_48k.opus",  659.0, 1318.0, 48000, 2, ["-c:a", "libopus", "-b:a", "96k"]),
        ("05_aac_44k.m4a",    698.0, 1397.0, 44100, 2, ["-c:a", "aac", "-b:a", "128k", "-movflags", "+faststart"]),
        ("06_mp3_48k.mp3",    440.0,  880.0, 48000, 2, ["-c:a", "libmp3lame", "-b:a", "128k"]),
    ]

    out: Dict[str, bytes] = {}
    with tempfile.TemporaryDirectory() as td:
        td_path = Path(td)
        for fname, f1, f2, sr, ch, args in specs:
            out[f"SeekTest/{fname}"] = _ffmpeg_two_tone(ffmpeg_bin, td_path, fname, f1, f2, sr, ch, half_dur_s, args)
    return out


def build_sd_image(
    output_path: Path,
    size_mib: int = 64,
    label: str = "DM5_SD",
    files: Optional[Dict[str, bytes]] = None,
) -> dict:
    """Build MBR + single FAT32 microSD raw image."""
    part_lba = 2048
    total_sectors = size_mib * 2048
    part_sectors = total_sectors - part_lba

    part = Fat32Partition(part_sectors, label, part_lba)
    if files is None:
        files = {
            "Notes/Meeting_2026/intro.wav": make_test_wav(0.5, 440.0),
            "Notes/Meeting_2026/Subfolder/deep_clip.wav": make_test_wav(0.5, 660.0),
            "Music/Ambient/tone.wav": make_test_wav(0.5, 523.25),
            "root_memo.wav": make_test_wav(0.3, 330.0),
        }

    for rel_path, content in sorted(files.items()):
        part.add_file(rel_path, content)

    output_path.parent.mkdir(parents=True, exist_ok=True)
    with open(output_path, "wb") as fp:
        fp.truncate(total_sectors * SECTOR_SIZE)
        # Write MBR with single FAT32 LBA primary partition (0x0C)
        mbr = bytearray(SECTOR_SIZE)
        struct.pack_into(
            "<BBBBBBBBII",
            mbr,
            446,
            0x00, 0xFE, 0xFF, 0xFF,
            0x0C, 0xFE, 0xFF, 0xFF,
            part_lba,
            part_sectors,
        )
        mbr[510] = 0x55
        mbr[511] = 0xAA
        fp.seek(0)
        fp.write(mbr)

        part.write_to(fp, part_lba * SECTOR_SIZE)

    return {
        "output": str(output_path),
        "size_mib": size_mib,
        "total_sectors": total_sectors,
        "part_lba": part_lba,
        "part_sectors": part_sectors,
        "files": len(files),
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Build virtual FAT32 microSD image for DM-5 QEMU")
    ap.add_argument("-o", "--output", type=Path, default=Path("build/sd_test.img"))
    ap.add_argument("--size-mib", type=int, default=64)
    ap.add_argument("--label", default="DM5_SD")
    args = ap.parse_args()

    info = build_sd_image(args.output, size_mib=args.size_mib, label=args.label)
    print(f"Built {info['output']} ({info['size_mib']} MiB, {info['files']} files)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
