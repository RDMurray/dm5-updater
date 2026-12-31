#!/usr/bin/env python3
"""
dm5ctl — Agent-friendly CLI and interactive console for the Olympus DM-5 emulator.

Examples:
  python emulator/control/dm5ctl.py start --detach
  python emulator/control/dm5ctl.py status --json
  python emulator/control/dm5ctl.py key tap MENU
  python emulator/control/dm5ctl.py key seq "MENU,DOWN,OK"
  python emulator/control/dm5ctl.py screen save build/screen.png
  python emulator/control/dm5ctl.py audio record build/out.wav --seconds 2
  python emulator/control/dm5ctl.py shell "help"
  python emulator/control/dm5ctl.py mmio --json
  python emulator/control/dm5ctl.py console
"""

from __future__ import annotations

import argparse
import json
import os
import shlex
import subprocess
import sys
import time
from pathlib import Path
from typing import Any, List, Optional

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parents[1]
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from dm5_protocol import (  # noqa: E402
    DEFAULT_CTL_PORT,
    DEFAULT_QMP_PORT,
    DEFAULT_UART_PORT,
    DM5Emulator,
    LS100_VALID_KEYS,
    VALID_KEYS,
)


def _default_fw() -> Path:
    return REPO_ROOT / "build/v151/st1/res251.bin"


def _default_emmc() -> Path:
    return REPO_ROOT / "build/emmc_v151.img"


def _emit(data: Any, as_json: bool) -> None:
    if as_json:
        print(json.dumps(data, indent=2))
    elif isinstance(data, str):
        print(data)
    elif isinstance(data, dict):
        for k, v in data.items():
            print(f"{k}: {v}")
    else:
        print(data)


def _connect(args: argparse.Namespace, eager: bool = False) -> DM5Emulator:
    emu = DM5Emulator(
        host=args.host,
        qmp_port=args.qmp_port,
        uart_port=args.uart_port,
        ctl_port=args.ctl_port,
    )
    if eager:
        emu.connect_existing()
    return emu


def cmd_start(args: argparse.Namespace) -> int:
    fw = Path(args.fw)
    emmc = Path(args.emmc) if args.emmc else None
    sd = Path(args.sd) if args.sd else None
    if not fw.exists():
        raise FileNotFoundError(f"Firmware not found: {fw}")

    emu = DM5Emulator(
        host=args.host,
        qmp_port=args.qmp_port,
        uart_port=args.uart_port,
        ctl_port=args.ctl_port,
    )

    if args.detach:
        cmd = DM5Emulator.build_qemu_cmd(
            fw_path=fw,
            emmc_path=emmc,
            sd_path=sd,
            qmp_port=args.qmp_port,
            uart_port=args.uart_port,
            ctl_port=args.ctl_port,
            gdb_port=args.gdb_port,
            boot_mode=args.boot_mode,
            boot_key=args.boot_key,
            trace_stderr=args.trace_stderr,
            start_paused=args.paused,
            machine=args.machine,
        )
        creationflags = 0
        if os.name == "nt":
            creationflags = subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP
        log_path = REPO_ROOT / "build" / "dm5_qemu.log"
        log_path.parent.mkdir(parents=True, exist_ok=True)
        log_fp = open(log_path, "wb")
        proc = subprocess.Popen(
            cmd,
            stdout=log_fp,
            stderr=log_fp,
            stdin=subprocess.DEVNULL,
            creationflags=creationflags,
        )
        deadline = time.monotonic() + 30.0
        status = None
        while time.monotonic() < deadline:
            try:
                status = emu.status()
                break
            except OSError:
                emu.ctl.close()
                time.sleep(0.15)
        log_fp.close()
        if status is None:
            raise TimeoutError(f"QEMU started (pid={proc.pid}) but sockets did not come up; see {log_path}")
        emu.close(terminate=False)
        _emit({"ok": True, "pid": proc.pid, "log": str(log_path), "status": status}, args.json)
        return 0

    status = emu.launch(
        fw_path=fw,
        emmc_path=emmc,
        sd_path=sd,
        gdb_port=args.gdb_port,
        boot_mode=args.boot_mode,
        boot_key=args.boot_key,
        trace_stderr=args.trace_stderr,
        start_paused=args.paused,
        machine=args.machine,
    )
    _emit(status, args.json)
    print("Emulator running in foreground. Press Ctrl+C to stop.", file=sys.stderr)
    try:
        while emu.proc and emu.proc.poll() is None:
            time.sleep(0.25)
    except KeyboardInterrupt:
        pass
    finally:
        emu.close(terminate=True)
    return 0


def cmd_console(args: argparse.Namespace) -> int:
    """Interactive agent/developer REPL."""
    emu = _connect(args, eager=True)
    print("Connected to Olympus DM-5 emulator. Type 'help' for commands, 'quit' to exit.")
    try:
        while True:
            try:
                line = input("dm5> ").strip()
            except EOFError:
                break
            if not line:
                continue
            parts = shlex.split(line)
            op = parts[0].lower()
            if op in ("quit", "exit"):
                break
            elif op == "help":
                print(
                    "Commands:\n"
                    "  status | regs | pause | resume | reset | stop-vm\n"
                    "  key tap <KEY> [ms] | key down <KEY> | key up <KEY> | key seq <K1,K2,...>\n"
                    "  switch hold|power|headphone|extmic on|off\n"
                    "  screen <out.png> | audio <out.wav> [seconds]\n"
                    "  shell <dm5-shell-cmd> | logs | mmio | mem <hex_addr> [words] | irq <num> [0|1]"
                )
            elif op == "status":
                print(json.dumps(emu.status(), indent=2))
            elif op == "regs":
                print(json.dumps(emu.regs(), indent=2))
            elif op == "pause":
                emu.pause(); print("paused")
            elif op == "resume":
                emu.resume(); print("resumed")
            elif op == "reset":
                emu.reset(); print("reset")
            elif op == "stop-vm":
                emu.close(terminate=True); print("stopped"); break
            elif op == "key" and len(parts) >= 3:
                sub = parts[1].lower()
                if sub == "tap":
                    ms = int(parts[3]) if len(parts) > 3 else 100
                    print(json.dumps(emu.key_tap(parts[2], hold_ms=ms)))
                elif sub == "down":
                    print(json.dumps(emu.key_event(parts[2], True)))
                elif sub == "up":
                    print(json.dumps(emu.key_event(parts[2], False)))
                elif sub == "seq":
                    print(json.dumps(emu.key_sequence(parts[2].split(","))))
            elif op == "switch" and len(parts) >= 3:
                val = parts[2].lower() in ("1", "on", "true")
                print(json.dumps(emu.set_switch(parts[1], val)))
            elif op == "screen" and len(parts) >= 2:
                print(json.dumps(emu.save_screenshot(Path(parts[1]))))
            elif op == "audio" and len(parts) >= 2:
                sec = float(parts[2]) if len(parts) > 2 else 1.0
                print(json.dumps(emu.record_audio_wav(Path(parts[1]), seconds=sec)))
            elif op == "shell":
                print(emu.uart.exec_shell(" ".join(parts[1:])))
            elif op == "logs":
                print(emu.uart.read_all())
            elif op == "mmio":
                print(json.dumps(emu.mmio_log(), indent=2))
            elif op == "mem" and len(parts) >= 2:
                addr = int(parts[1], 0)
                words = int(parts[2]) if len(parts) > 2 else 16
                print(emu.mem_read_hex(addr, words))
            elif op == "irq" and len(parts) >= 2:
                lvl = int(parts[2]) if len(parts) > 2 else 1
                print(json.dumps(emu.inject_irq(int(parts[1], 0), lvl)))
            else:
                print(f"Unknown command: {line}")
    finally:
        emu.close(terminate=False)
    return 0


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(prog="dm5ctl", description="Olympus DM-5 emulator agent/CLI controller")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--qmp-port", type=int, default=DEFAULT_QMP_PORT)
    ap.add_argument("--uart-port", type=int, default=DEFAULT_UART_PORT)
    ap.add_argument("--ctl-port", type=int, default=DEFAULT_CTL_PORT)
    ap.add_argument("--json", action="store_true", help="Emit machine-readable JSON output")

    sub = ap.add_subparsers(dest="command", required=True)

    p_start = sub.add_parser("start", help="Launch Olympus DM-5 QEMU emulator")
    p_start.add_argument("--fw", default=str(_default_fw()))
    p_start.add_argument("--emmc", default=str(_default_emmc()))
    p_start.add_argument("--sd", default=None, help="Optional raw FAT32 microSD image attached to SDHI0 (D:)")
    p_start.add_argument("--gdb-port", type=int, default=None)
    p_start.add_argument("--boot-mode", choices=["sdram", "sram"], default="sdram")
    p_start.add_argument("--boot-key", default=None, help="Key held at reset (e.g. F1 for dual-boot Slot 2)")
    p_start.add_argument("--trace-stderr", action="store_true")
    p_start.add_argument("--paused", action="store_true")
    p_start.add_argument("--machine", choices=["olympus-dm5", "olympus-ls100"],
                         default="olympus-dm5")
    p_start.add_argument("--detach", action="store_true")

    sub.add_parser("stop", help="Shutdown running emulator")
    sub.add_parser("status", help="Query CPU, MMU, timer, LCD, LED, and audio status")
    sub.add_parser("regs", help="Dump ARM1176 GPRs and CP15 registers")
    sub.add_parser("pause", help="Pause emulated CPU")
    sub.add_parser("resume", help="Resume emulated CPU")
    sub.add_parser("reset", help="Reset emulated DM-5")
    p_mmio = sub.add_parser("mmio", help="Fetch recent or first-seen unique MMIO trace events")
    p_mmio.add_argument("--unique", action="store_true", help="Return first-seen unique MMIO addresses")
    sub.add_parser("console", help="Interactive DM-5 control REPL")

    p_key = sub.add_parser("key", help="Send DM-5 button inputs")
    p_key.add_argument("action", choices=["tap", "down", "up", "seq", "list"])
    p_key.add_argument("target", nargs="?", default="")
    p_key.add_argument("--ms", type=int, default=200)
    p_key.add_argument("--gap-ms", type=int, default=250)

    p_sw = sub.add_parser("switch", help="Control power, LS-100 hold, or DM-5 headphone/extmic")
    p_sw.add_argument("name", choices=["hold", "power", "headphone", "extmic"])
    p_sw.add_argument("state", choices=["on", "off"])

    p_scr = sub.add_parser("screen", help="Capture LCD framebuffer")
    p_scr.add_argument("action", choices=["save", "info"])
    p_scr.add_argument("out", nargs="?", default="build/dm5_screen.png")

    p_aud = sub.add_parser("audio", help="Capture PCM audio output")
    p_aud.add_argument("action", choices=["record", "stats"])
    p_aud.add_argument("out", nargs="?", default="build/dm5_audio.wav")
    p_aud.add_argument("--seconds", type=float, default=1.0)

    p_sh = sub.add_parser("shell", help="Execute command on DM-5 UART0 debug shell")
    p_sh.add_argument("cmd")
    p_sh.add_argument("--wait", type=float, default=0.4)

    p_mem = sub.add_parser("mem", help="Inspect guest physical memory")
    p_mem.add_argument("addr")
    p_mem.add_argument("--words", type=int, default=16)

    p_irq = sub.add_parser("irq", help="Inject an AINT IRQ (0..95)")
    p_irq.add_argument("num", type=int)
    p_irq.add_argument("--level", type=int, default=1)

    return ap


def main(argv: Optional[List[str]] = None) -> int:
    ap = build_parser()
    args = ap.parse_args(argv)

    if args.command == "start":
        return cmd_start(args)
    if args.command == "console":
        return cmd_console(args)
    if args.command == "key" and args.action == "list":
        _emit({"keys": VALID_KEYS, "ls100_keys": LS100_VALID_KEYS}, args.json)
        return 0

    emu = _connect(args)
    try:
        if args.command == "stop":
            emu.close(terminate=True)
            _emit({"ok": True, "stopped": True}, args.json)
            return 0
        elif args.command == "status":
            _emit(emu.status(), args.json)
        elif args.command == "regs":
            _emit(emu.regs(), args.json)
        elif args.command == "pause":
            emu.pause(); _emit({"ok": True, "paused": True}, args.json)
        elif args.command == "resume":
            emu.resume(); _emit({"ok": True, "resumed": True}, args.json)
        elif args.command == "reset":
            emu.reset(); _emit({"ok": True, "reset": True}, args.json)
        elif args.command == "mmio":
            _emit(emu.mmio_unique() if args.unique else emu.mmio_log(), args.json)
        elif args.command == "key":
            if args.action == "tap":
                _emit(emu.key_tap(args.target, hold_ms=args.ms), args.json)
            elif args.action == "down":
                _emit(emu.key_event(args.target, True), args.json)
            elif args.action == "up":
                _emit(emu.key_event(args.target, False), args.json)
            elif args.action == "seq":
                keys = [k.strip() for k in args.target.split(",") if k.strip()]
                _emit(emu.key_sequence(keys, hold_ms=args.ms, gap_ms=args.gap_ms), args.json)
        elif args.command == "switch":
            result = emu.set_switch(args.name, args.state == "on")
            _emit(result, args.json)
            return 0 if result.get("ok") else 1
        elif args.command == "screen":
            if args.action == "save":
                _emit(emu.save_screenshot(Path(args.out)), args.json)
            else:
                w, h, _, meta = emu.screen_raw()
                meta.pop("rgba_b64", None)
                _emit(meta, args.json)
        elif args.command == "audio":
            if args.action == "stats":
                pcm, sr, ch, meta = emu.audio_drain()
                meta.pop("pcm_b64", None)
                meta["drained_bytes"] = len(pcm)
                _emit(meta, args.json)
            else:
                res = emu.record_audio_wav(Path(args.out), seconds=args.seconds)
                _emit(res, args.json)
        elif args.command == "shell":
            emu.uart.connect()
            time.sleep(0.1)
            out = emu.uart.exec_shell(args.cmd, wait_s=args.wait)
            _emit({"ok": True, "output": out} if args.json else out, args.json)
        elif args.command == "mem":
            out = emu.mem_read_hex(int(args.addr, 0), words=args.words)
            _emit({"ok": True, "dump": out} if args.json else out, args.json)
        elif args.command == "irq":
            _emit(emu.inject_irq(args.num, level=args.level), args.json)
    finally:
        emu.close(terminate=False)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
