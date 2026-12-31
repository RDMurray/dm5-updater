#!/usr/bin/env python3
"""Package Standalone ThreadX OS binaries into Dual-Boot Slot-2 & eMMC images."""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DUALBOOT_TOOL = ROOT / "emulator" / "tools" / "build_dualboot_image.py"
EMMC_TOOL = ROOT / "emulator" / "tools" / "build_emmc_image.py"


def run(cmd: list[str]) -> None:
    print("+", " ".join(cmd))
    subprocess.run(cmd, check=True)


def package_device(device: str, trigger_key: str, with_emmc: bool) -> None:
    build_dir = ROOT / "build" / f"os-{device}"
    slot2_bin = build_dir / "threadx_os.bin"
    if not slot2_bin.exists():
        raise FileNotFoundError(f"Missing {slot2_bin}. Build os-{device} first.")

    if device == "dm5":
        fw_out = build_dir / "t2020_firm_threadx.bin"
        emmc_out = build_dir / "emmc_threadx.img"
        entry_addr = "0x30000000"
    else:
        fw_out = build_dir / "t4018_firm_threadx.bin"
        emmc_out = build_dir / "emmc_threadx.img"
        entry_addr = "0x300000CC"

    run([
        sys.executable, str(DUALBOOT_TOOL),
        "--device", device,
        "--slot2-bin", str(slot2_bin),
        "--trigger-key", trigger_key,
        "--default-slot", "1",
        "--load-addr", "0x30000000",
        "--entry-addr", entry_addr,
        "-o", str(fw_out),
    ])

    if with_emmc:
        cmd = [
            sys.executable, str(EMMC_TOOL),
            "--device", device,
            "--fw", str(fw_out),
            "-o", str(emmc_out),
        ]
        if device == "ls100":
            dm5_st2 = ROOT / "build" / "v151" / "st2"
            if dm5_st2.exists():
                cmd += ["--omf-dir", str(dm5_st2)]
        run(cmd)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--device", choices=["dm5", "ls100", "all"], default="all")
    ap.add_argument("--trigger-key", default="F1")
    ap.add_argument("--no-emmc", action="store_true")
    args = ap.parse_args()

    devices = ["dm5", "ls100"] if args.device == "all" else [args.device]
    for dev in devices:
        package_device(dev, args.trigger_key, not args.no_emmc)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
