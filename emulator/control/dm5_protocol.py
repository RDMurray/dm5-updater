#!/usr/bin/env python3
"""
Unified control protocol and client for the Olympus DM-5 QEMU emulator.

Bridges:
  - QEMU QMP (JSON): pause/resume/reset/quit/memory read
  - dm5-ctl (JSON-lines over serial1): status, regs, keys, switches, LCD screen,
    PCM audio ring drain, MMIO trace log, IRQ injection
  - UART0 (serial0): Olympus DM-5 built-in interactive debug shell & boot logs
"""

from __future__ import annotations

import base64
import json
import math
import os
import socket
import struct
import subprocess
import threading
import time
import wave
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

DEFAULT_QMP_PORT = 4444
DEFAULT_UART_PORT = 4445
DEFAULT_CTL_PORT = 4446
DEFAULT_GDB_PORT = 1234

VALID_KEYS = [
    "F1", "F2", "F3",
    "UP", "DOWN", "LEFT", "RIGHT", "OK",
    "STOP", "REC", "ERASE", "LIST", "MENU", "VOICE",
    "VOL_UP", "VOL_DOWN",
]

# LS-100 names accepted by the olympus-ls100 machine (see olympus_dm5.c
# for evidence/inference status; BIT0..BIT19 are raw 5x4 matrix bits).
LS100_VALID_KEYS = [
    "F1", "FN1", "F2", "F3",
    "UP", "DOWN", "LEFT", "RIGHT", "OK",
    "STOP", "REC", "ERASE", "LIST", "MENU", "HOME", "PLAY",
    "S_UP", "S_DOWN", "VOL_UP", "VOL_DOWN",
] + [f"BIT{i}" for i in range(20)]


def win_to_wsl_path(p: Path) -> str:
    """Convert a Windows path like C:\\Users\\... to /mnt/c/Users/..."""
    resolved = str(p.resolve())
    if len(resolved) >= 2 and resolved[1] == ":":
        drive = resolved[0].lower()
        rest = resolved[2:].replace("\\", "/")
        return f"/mnt/{drive}{rest}"
    return resolved.replace("\\", "/")


class QmpClient:
    """Minimal synchronous QMP client."""

    def __init__(self, host: str = "127.0.0.1", port: int = DEFAULT_QMP_PORT, timeout: float = 5.0):
        self.host = host
        self.port = port
        self.timeout = timeout
        self._sock: Optional[socket.socket] = None
        self._fp = None
        self._lock = threading.Lock()

    def connect(self) -> None:
        s = socket.create_connection((self.host, self.port), timeout=self.timeout)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        s.settimeout(self.timeout)
        self._sock = s
        self._fp = s.makefile("rb", buffering=65536)
        # Read QMP greeting
        self._readline_json()
        # Negotiate capabilities
        self.execute("qmp_capabilities")

    def close(self) -> None:
        if self._fp:
            try:
                self._fp.close()
            except OSError:
                pass
        if self._sock:
            try:
                self._sock.close()
            except OSError:
                pass
        self._sock = None
        self._fp = None

    def _readline_json(self) -> Dict[str, Any]:
        assert self._fp is not None
        while True:
            line = self._fp.readline()
            if not line:
                raise ConnectionError("QMP connection closed")
            msg = json.loads(line.decode("utf-8", errors="replace"))
            # Skip async events while waiting for command response
            if "event" in msg and "return" not in msg and "error" not in msg and "QMP" not in msg:
                continue
            return msg

    def execute(self, command: str, arguments: Optional[Dict[str, Any]] = None) -> Any:
        with self._lock:
            if self._sock is None:
                self.connect()
            payload: Dict[str, Any] = {"execute": command}
            if arguments is not None:
                payload["arguments"] = arguments
            raw = (json.dumps(payload) + "\n").encode("utf-8")
            assert self._sock is not None
            self._sock.sendall(raw)
            resp = self._readline_json()
            if "error" in resp:
                raise RuntimeError(f"QMP error: {resp['error']}")
            return resp.get("return")

    def hmp(self, cmd: str) -> str:
        return str(self.execute("human-monitor-command", {"command-line": cmd}) or "")


class CtlClient:
    """Client for the dm5-ctl JSON-lines socket (serial1)."""

    def __init__(self, host: str = "127.0.0.1", port: int = DEFAULT_CTL_PORT, timeout: float = 5.0):
        self.host = host
        self.port = port
        self.timeout = timeout
        self._sock: Optional[socket.socket] = None
        self._fp = None
        self._lock = threading.Lock()

    def connect(self) -> None:
        s = socket.create_connection((self.host, self.port), timeout=self.timeout)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        s.settimeout(self.timeout)
        self._sock = s
        self._fp = s.makefile("rb", buffering=65536)

    def close(self) -> None:
        if self._fp:
            try:
                self._fp.close()
            except OSError:
                pass
        if self._sock:
            try:
                self._sock.close()
            except OSError:
                pass
        self._sock = None
        self._fp = None

    def request(self, payload: Dict[str, Any]) -> Dict[str, Any]:
        with self._lock:
            if self._sock is None:
                self.connect()
            assert self._sock is not None and self._fp is not None
            line = (json.dumps(payload, separators=(",", ":")) + "\n").encode("utf-8")
            self._sock.sendall(line)
            resp_line = self._fp.readline()
            if not resp_line:
                raise ConnectionError("dm5-ctl connection closed")
            return json.loads(resp_line.decode("utf-8", errors="replace"))


class UartClient:
    """Async-buffered UART0 client for DM-5 boot logs and built-in debug shell."""

    def __init__(self, host: str = "127.0.0.1", port: int = DEFAULT_UART_PORT):
        self.host = host
        self.port = port
        self._sock: Optional[socket.socket] = None
        self._buf = bytearray()
        self._lock = threading.Lock()
        self._stop = threading.Event()
        self._thread: Optional[threading.Thread] = None

    def connect(self, timeout: float = 5.0) -> None:
        s = socket.create_connection((self.host, self.port), timeout=timeout)
        s.settimeout(0.2)
        self._sock = s
        self._stop.clear()
        self._thread = threading.Thread(target=self._reader_loop, daemon=True)
        self._thread.start()

    def _reader_loop(self) -> None:
        while not self._stop.is_set() and self._sock is not None:
            try:
                data = self._sock.recv(4096)
                if not data:
                    break
                with self._lock:
                    self._buf.extend(data)
                    if len(self._buf) > 512 * 1024:
                        del self._buf[: len(self._buf) - 512 * 1024]
            except socket.timeout:
                continue
            except OSError:
                break

    def send(self, text: str) -> None:
        if self._sock is None:
            self.connect()
        assert self._sock is not None
        self._sock.sendall(text.encode("utf-8"))

    def read_all(self, clear: bool = False) -> str:
        with self._lock:
            out = self._buf.decode("utf-8", errors="replace")
            if clear:
                self._buf.clear()
            return out

    def exec_shell(self, cmd: str, wait_s: float = 0.4) -> str:
        with self._lock:
            start_len = len(self._buf)
        # CR only: the LS-100 shell executes on CR and a following LF
        # poisons the next command ("no such a command"); DM-5 shell
        # also accepts CR.
        self.send(cmd.rstrip("\r\n") + "\r")
        time.sleep(wait_s)
        with self._lock:
            return self._buf[start_len:].decode("utf-8", errors="replace")

    def close(self) -> None:
        self._stop.set()
        if self._sock:
            try:
                self._sock.close()
            except OSError:
                pass
            self._sock = None


class DM5Emulator:
    """High-level controller for launching and interacting with the DM-5 emulator."""

    def __init__(
        self,
        host: str = "127.0.0.1",
        qmp_port: int = DEFAULT_QMP_PORT,
        uart_port: int = DEFAULT_UART_PORT,
        ctl_port: int = DEFAULT_CTL_PORT,
        usb_cdc_port: Optional[int] = None,
    ):
        self.host = host
        self.qmp_port = qmp_port
        self.uart_port = uart_port
        self.ctl_port = ctl_port
        self.usb_cdc_port = usb_cdc_port
        self.qmp = QmpClient(host, qmp_port)
        self.ctl = CtlClient(host, ctl_port)
        self.uart = UartClient(host, uart_port)
        self.usb_cdc = UartClient(host, usb_cdc_port) if usb_cdc_port is not None else None
        self.proc: Optional[subprocess.Popen] = None

    @staticmethod
    def build_qemu_cmd(
        fw_path: Path,
        emmc_path: Optional[Path] = None,
        sd_path: Optional[Path] = None,
        qmp_port: int = DEFAULT_QMP_PORT,
        uart_port: int = DEFAULT_UART_PORT,
        ctl_port: int = DEFAULT_CTL_PORT,
        usb_cdc_port: Optional[int] = None,
        gdb_port: Optional[int] = None,
        boot_mode: str = "sdram",
        boot_key: Optional[str] = None,
        trace_stderr: bool = False,
        start_paused: bool = False,
        machine: str = "olympus-dm5",
        qemu_bin_wsl: Optional[str] = None,
    ) -> List[str]:
        if qemu_bin_wsl is None:
            qemu_bin_wsl = (os.environ.get("OLYMPUS_QEMU")
                            or os.environ.get("LS100_QEMU")
                            or "/home/robbie/src/dm5-qemu/build/qemu-system-arm")
        append_flags: List[str] = []
        if boot_mode == "sram":
            append_flags.append("boot=sram")
        if boot_key:
            append_flags.append(f"bootkey={boot_key}")
        if trace_stderr:
            append_flags.append("trace=stderr")

        qemu_args = [
            qemu_bin_wsl,
            "-M", machine,
            "-accel", "tcg,tb-size=256",
            "-display", "none",
            "-kernel", win_to_wsl_path(fw_path),
            "-qmp", f"tcp:127.0.0.1:{qmp_port},server=on,wait=off",
            "-serial", f"tcp:127.0.0.1:{uart_port},server=on,wait=off",
            "-serial", f"tcp:127.0.0.1:{ctl_port},server=on,wait=off",
        ]
        if usb_cdc_port is not None:
            qemu_args += [
                "-serial", f"tcp:127.0.0.1:{usb_cdc_port},server=on,wait=off",
            ]
        if emmc_path is not None and emmc_path.exists():
            qemu_args += [
                "-drive", f"file={win_to_wsl_path(emmc_path)},if=none,id=emmc,format=raw",
            ]
        if sd_path is not None and sd_path.exists():
            qemu_args += [
                "-drive", f"file={win_to_wsl_path(sd_path)},if=none,id=sd,format=raw",
            ]
        if append_flags:
            qemu_args += ["-append", " ".join(append_flags)]
        if gdb_port is not None:
            qemu_args += ["-gdb", f"tcp:127.0.0.1:{gdb_port}"]
        if start_paused:
            qemu_args += ["-S"]

        if os.name == "nt":
            return ["wsl", "-d", "Ubuntu", "--"] + qemu_args
        return qemu_args

    def launch(
        self,
        fw_path: Path,
        emmc_path: Optional[Path] = None,
        sd_path: Optional[Path] = None,
        gdb_port: Optional[int] = None,
        boot_mode: str = "sdram",
        boot_key: Optional[str] = None,
        trace_stderr: bool = False,
        start_paused: bool = False,
        machine: str = "olympus-dm5",
        qemu_bin: Optional[str] = None,
        wait_ready_s: float = 30.0,
    ) -> Dict[str, Any]:
        cmd = self.build_qemu_cmd(
            fw_path=fw_path,
            emmc_path=emmc_path,
            sd_path=sd_path,
            qmp_port=self.qmp_port,
            uart_port=self.uart_port,
            ctl_port=self.ctl_port,
            usb_cdc_port=self.usb_cdc_port,
            gdb_port=gdb_port,
            boot_mode=boot_mode,
            boot_key=boot_key,
            trace_stderr=trace_stderr,
            start_paused=start_paused,
            machine=machine,
            qemu_bin_wsl=qemu_bin,
        )
        self.proc = subprocess.Popen(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            stdin=subprocess.DEVNULL,
        )

        deadline = time.monotonic() + wait_ready_s
        last_err: Optional[Exception] = None
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                err_txt = (self.proc.stderr.read() or b"").decode("utf-8", errors="replace")
                raise RuntimeError(f"QEMU exited early (rc={self.proc.returncode}): {err_txt}")
            try:
                self.qmp.connect()
                self.ctl.connect()
                self.uart.connect()
                if self.usb_cdc is not None:
                    self.usb_cdc.connect()
                return self.status()
            except OSError as exc:
                last_err = exc
                self.qmp.close()
                self.ctl.close()
                self.uart.close()
                if self.usb_cdc is not None:
                    self.usb_cdc.close()
                time.sleep(0.15)
        raise TimeoutError(f"Timed out waiting for DM-5 emulator sockets: {last_err}")

    def connect_existing(self) -> Dict[str, Any]:
        self.qmp.connect()
        self.ctl.connect()
        self.uart.connect()
        return self.status()

    def close(self, terminate: bool = False) -> None:
        if terminate:
            try:
                self.qmp.execute("quit")
            except Exception:
                pass
        if self.usb_cdc is not None:
            self.usb_cdc.close()
        self.uart.close()
        self.ctl.close()
        self.qmp.close()
        if self.proc is not None:
            if terminate:
                try:
                    self.proc.wait(timeout=3.0)
                except subprocess.TimeoutExpired:
                    self.proc.kill()
                    self.proc.wait(timeout=2.0)
            for stream in (self.proc.stdout, self.proc.stderr):
                if stream is not None:
                    try:
                        stream.close()
                    except OSError:
                        pass
            self.proc = None

    # ---- High-level Agent Operations ----

    def status(self) -> Dict[str, Any]:
        return self.ctl.request({"cmd": "status"})

    def regs(self) -> Dict[str, Any]:
        return self.ctl.request({"cmd": "regs"})

    def pause(self) -> None:
        self.qmp.execute("stop")

    def resume(self) -> None:
        self.qmp.execute("cont")

    def reset(self) -> None:
        self.qmp.execute("system_reset")

    def mem_read_hex(self, addr: int, words: int = 16) -> str:
        return self.qmp.hmp(f"xp/{words}wx 0x{addr:08x}")

    def key_event(self, key: str, down: bool) -> Dict[str, Any]:
        return self.ctl.request({"cmd": "key", "key": key.upper(), "down": bool(down)})

    def key_tap(self, key: str, hold_ms: int = 200) -> Dict[str, Any]:
        r1 = self.key_event(key, True)
        time.sleep(hold_ms / 1000.0)
        r2 = self.key_event(key, False)
        return {"ok": r1.get("ok") and r2.get("ok"), "key": key.upper(), "hold_ms": hold_ms}

    def key_sequence(self, keys: List[str], hold_ms: int = 200, gap_ms: int = 250) -> Dict[str, Any]:
        results = []
        for idx, k in enumerate(keys):
            results.append(self.key_tap(k.strip(), hold_ms=hold_ms))
            if idx + 1 < len(keys):
                time.sleep(gap_ms / 1000.0)
        return {"ok": all(r["ok"] for r in results), "sequence": results}

    def set_switch(self, name: str, value: bool) -> Dict[str, Any]:
        return self.ctl.request({"cmd": "switch", "name": name.lower(), "value": bool(value)})

    def screen_raw(self) -> Tuple[int, int, bytes, Dict[str, Any]]:
        resp = self.ctl.request({"cmd": "screen"})
        rgba = base64.b64decode(resp.get("rgba_b64", ""))
        return int(resp["width"]), int(resp["height"]), rgba, resp

    def screen_raw_if_changed(
        self, last_hash: Optional[str] = None
    ) -> Tuple[int, int, Optional[bytes], str, Dict[str, Any]]:
        req: Dict[str, Any] = {"cmd": "screen"}
        if last_hash:
            req["since"] = last_hash
        resp = self.ctl.request(req)
        fb_hash = str(resp.get("hash", ""))
        if resp.get("unchanged"):
            return int(resp["width"]), int(resp["height"]), None, fb_hash, resp
        rgba = base64.b64decode(resp.get("rgba_b64", ""))
        return int(resp["width"]), int(resp["height"]), rgba, fb_hash, resp

    def save_screenshot(self, out_path: Path) -> Dict[str, Any]:
        from PIL import Image  # installed in environment

        w, h, rgba, meta = self.screen_raw()
        img = Image.frombytes("RGBA", (w, h), rgba)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        img.save(out_path)
        return {
            "ok": True,
            "path": str(out_path),
            "width": w,
            "height": h,
            "fb_addr": meta.get("fb_addr"),
            "enabled": meta.get("enabled"),
            "backlight": meta.get("backlight"),
        }

    def audio_drain(self) -> Tuple[bytes, int, int, Dict[str, Any]]:
        resp = self.ctl.request({"cmd": "audio_drain"})
        pcm = base64.b64decode(resp.get("pcm_b64", ""))
        return pcm, int(resp.get("sample_rate", 44100)), int(resp.get("channels", 2)), resp

    def record_audio_wav(self, out_path: Path, seconds: float = 1.0) -> Dict[str, Any]:
        buf = bytearray()
        sr, ch = 16000, 2
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            chunk, sr, ch, _ = self.audio_drain()
            if chunk:
                buf.extend(chunk)
            time.sleep(0.05)

        out_path.parent.mkdir(parents=True, exist_ok=True)
        with wave.open(str(out_path), "wb") as wf:
            wf.setnchannels(ch)
            wf.setsampwidth(2)
            wf.setframerate(sr)
            wf.writeframes(bytes(buf))

        # Compute RMS / peak on 16-bit LE samples
        n_samples = len(buf) // 2
        rms = 0.0
        peak = 0
        if n_samples > 0:
            samples = struct.unpack(f"<{n_samples}h", buf[: n_samples * 2])
            peak = max(abs(x) for x in samples)
            rms = math.sqrt(sum(x * x for x in samples) / n_samples)

        return {
            "ok": True,
            "path": str(out_path),
            "bytes": len(buf),
            "sample_rate": sr,
            "channels": ch,
            "rms": round(rms, 2),
            "peak": peak,
        }

    def mmio_log(self) -> Dict[str, Any]:
        return self.ctl.request({"cmd": "mmio_log"})

    def mmio_unique(self) -> Dict[str, Any]:
        return self.ctl.request({"cmd": "mmio_unique"})

    def set_trace(self, enabled: bool = True, stderr: bool = False) -> Dict[str, Any]:
        return self.ctl.request({"cmd": "trace", "enabled": enabled, "stderr": stderr})

    def inject_irq(self, num: int, level: int = 1) -> Dict[str, Any]:
        return self.ctl.request({"cmd": "irq", "num": num, "level": level})

    def sd_eject(self) -> Dict[str, Any]:
        return self.ctl.request({"cmd": "sd_eject"})

    def sd_insert(self) -> Dict[str, Any]:
        return self.ctl.request({"cmd": "sd_insert"})

    def set_usb(self, vbus: Optional[bool] = None, dtr: Optional[bool] = None) -> Dict[str, Any]:
        payload: Dict[str, Any] = {"cmd": "usb"}
        if vbus is not None:
            payload["vbus"] = bool(vbus)
        if dtr is not None:
            payload["dtr"] = bool(dtr)
        return self.ctl.request(payload)
