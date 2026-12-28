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
import struct
import sys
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
