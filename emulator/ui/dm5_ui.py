#!/usr/bin/env python3
"""
dm5-ui — Basic Desktop UI for the Olympus DM-5 Digital Voice Recorder Emulator.

Features:
  - Live 240x320 color LCD viewport (scaled 2x to 480x640)
  - Clickable Olympus DM-5 front-panel buttons + PC keyboard bindings (keymap.json)
  - REC / PLAY / Backlight LED indicators and HOLD / POWER switches
  - Real-time host audio playback via Windows winmm.dll (mute + volume slider)
  - Collapsible UART0 debug shell console drawer
  - Can auto-launch QEMU or attach to an already-running emulator (--connect)
"""

from __future__ import annotations

import argparse
import json
import queue
import sys
import threading
import time
import tkinter as tk
from pathlib import Path
from tkinter import filedialog, scrolledtext, ttk
from typing import Any, Dict, Optional, Set

from PIL import Image, ImageTk

UI_DIR = Path(__file__).resolve().parent
REPO_ROOT = UI_DIR.parents[1]
CTRL_DIR = REPO_ROOT / "emulator" / "control"
for p in (str(UI_DIR), str(CTRL_DIR)):
    if p not in sys.path:
        sys.path.insert(0, p)

from dm5_protocol import (  # noqa: E402
    DEFAULT_CTL_PORT,
    DEFAULT_QMP_PORT,
    DEFAULT_UART_PORT,
    DM5Emulator,
)
from win_audio import WinMMPlayer  # noqa: E402


def _default_fw() -> Path:
    return REPO_ROOT / "agent-trees/run-DM5-F/downloads/v151_extracted/st1_extracted/res251.bin"


def _default_emmc() -> Path:
    return REPO_ROOT / "build/emmc_v151.img"


def _default_slot2_fw() -> Path:
    return REPO_ROOT / "build/t2020_firm_folder_mode.bin"


def _default_slot2_emmc() -> Path:
    return REPO_ROOT / "build/emmc_folder_mode.img"


def _default_sd() -> Path:
    return REPO_ROOT / "build/sd_test.img"


def _resolve_slot_launch_cfg(
    slot: int,
    base_cfg: Dict[str, Any],
) -> Dict[str, Any]:
    """Build QEMU launch parameters for Slot 1 (stock) or Slot 2 (Folder Mode)."""
    slot2_fw = _default_slot2_fw()
    slot2_emmc = _default_slot2_emmc()
    sd = base_cfg.get("sd_path")
    if sd is None and _default_sd().exists():
        sd = _default_sd()

    if slot == 2:
        fw = base_cfg.get("slot2_fw") or slot2_fw
        emmc = base_cfg.get("slot2_emmc") or slot2_emmc
        return {
            "slot": 2,
            "fw_path": fw,
            "emmc_path": emmc if emmc.exists() else None,
            "sd_path": sd if (sd is not None and sd.exists()) else None,
            "boot_mode": "sram",
            "boot_key": None,
        }

    # Slot 1: if a Folder Mode dual-boot image is available, boot it via F1 recovery path;
    # otherwise boot unmodified stock res251.bin directly.
    fw2 = base_cfg.get("slot2_fw") or slot2_fw
    emmc2 = base_cfg.get("slot2_emmc") or slot2_emmc
    if fw2.exists() and emmc2.exists() and base_cfg.get("use_dualboot_for_slot1", True):
        return {
            "slot": 1,
            "fw_path": fw2,
            "emmc_path": emmc2,
            "sd_path": sd if (sd is not None and sd.exists()) else None,
            "boot_mode": "sram",
            "boot_key": "F1",
        }
    return {
        "slot": 1,
        "fw_path": base_cfg.get("stock_fw") or _default_fw(),
        "emmc_path": base_cfg.get("stock_emmc") or _default_emmc(),
        "sd_path": sd if (sd is not None and sd.exists()) else None,
        "boot_mode": "sdram",
        "boot_key": None,
    }


def load_keymap(path: Optional[Path] = None) -> Dict[str, Any]:
    kp = path or (UI_DIR / "keymap.json")
    return json.loads(kp.read_text(encoding="utf-8"))


class DM5DesktopUI:
    """Tkinter front-panel UI for the Olympus DM-5 emulator."""

    def __init__(
        self,
        root: tk.Tk,
        emu: DM5Emulator,
        owns_qemu: bool,
        scale: int = 2,
        keymap_path: Optional[Path] = None,
        launch_cfg: Optional[Dict[str, Any]] = None,
        base_cfg: Optional[Dict[str, Any]] = None,
    ):
        self.root = root
        self.emu = emu
        self.owns_qemu = owns_qemu
        self.scale = scale
        self.keymap = load_keymap(keymap_path)
        self.key_bindings: Dict[str, str] = self.keymap.get("keys", {})
        self.switch_bindings: Dict[str, str] = self.keymap.get("switches", {})
        self._launch_cfg: Dict[str, Any] = dict(launch_cfg or {})
        self._base_cfg: Dict[str, Any] = dict(base_cfg or {})
        self._active_slot: Optional[int] = self._launch_cfg.get("slot")
        self._rebooting = False
        self._reboot_status: Optional[str] = None

        self.player = WinMMPlayer(sample_rate=44100, channels=2)
        self._stop = threading.Event()
        self._pressed_keysym: Set[str] = set()
        self._hold_state = False
        self._power_state = True
        self._latest_rgba: Optional[bytes] = None
        self._latest_w = 240
        self._latest_h = 320
        self._latest_fb_hash: Optional[str] = None
        self._frame_dirty = False
        self._latest_status: Dict[str, Any] = {}
        self._frame_count = 0
        self._fps_t0 = time.monotonic()
        self._fps = 0.0
        self._speed_t0 = time.monotonic()
        self._speed_ticks0: Optional[int] = None
        self._speed_x = 1.0
        self._lock = threading.Lock()
        self._photo: Optional[ImageTk.PhotoImage] = None
        self._uart_cursor = 0
        self._console_visible = False
        self._input_q: "queue.Queue[tuple[str, Any]]" = queue.Queue()

        self._build_ui()
        self._bind_keyboard()

        self._input_thread = threading.Thread(target=self._input_worker, daemon=True)
        self._input_thread.start()
        self._poll_thread = threading.Thread(target=self._poll_loop, daemon=True)
        self._poll_thread.start()
        self.root.after(30, self._ui_refresh)
        self.root.protocol("WM_DELETE_WINDOW", self._on_close)

    def _build_ui(self) -> None:
        self.root.title("Olympus DM-5 Emulator")
        self.root.configure(bg="#181b20")
        self.root.resizable(False, False)

        outer = tk.Frame(self.root, bg="#181b20", padx=12, pady=12)
        outer.pack(fill=tk.BOTH, expand=True)

        # Left column: DM-5 body (LCD + LEDs + front-panel buttons)
        body = tk.Frame(outer, bg="#22262e", bd=2, relief=tk.RIDGE, padx=14, pady=12)
        body.pack(side=tk.LEFT, fill=tk.Y)

        # Top branding + LED indicators
        top_bar = tk.Frame(body, bg="#22262e")
        top_bar.pack(fill=tk.X, pady=(0, 8))

        tk.Label(
            top_bar,
            text="OLYMPUS  DM-5",
            font=("Segoe UI", 12, "bold"),
            fg="#e5e9f0",
            bg="#22262e",
        ).pack(side=tk.LEFT)

        led_box = tk.Frame(top_bar, bg="#22262e")
        led_box.pack(side=tk.RIGHT)
        self.lbl_rec_led = tk.Label(led_box, text="● REC", fg="#555", bg="#22262e", font=("Segoe UI", 9, "bold"))
        self.lbl_rec_led.pack(side=tk.LEFT, padx=4)
        self.lbl_play_led = tk.Label(led_box, text="● PLAY", fg="#555", bg="#22262e", font=("Segoe UI", 9, "bold"))
        self.lbl_play_led.pack(side=tk.LEFT, padx=4)

        # LCD bezel + Canvas
        bezel = tk.Frame(body, bg="#0a0c0f", bd=4, relief=tk.SUNKEN)
        bezel.pack(pady=(0, 10))
        self.lcd_w = 240 * self.scale
        self.lcd_h = 320 * self.scale
        self.canvas = tk.Canvas(
            bezel, width=self.lcd_w, height=self.lcd_h, bg="#000000", highlightthickness=0
        )
        self.canvas.pack()
        blank = Image.new("RGBA", (self.lcd_w, self.lcd_h), (0, 0, 0, 255))
        self._photo = ImageTk.PhotoImage(blank)
        self._img_id = self.canvas.create_image(0, 0, anchor=tk.NW, image=self._photo)

        # Function buttons row (F1, F2, F3)
        f_row = tk.Frame(body, bg="#22262e")
        f_row.pack(fill=tk.X, pady=(0, 8))
        for k in ("F1", "F2", "F3"):
            self._make_dm5_button(f_row, k, k, bg="#363c48", width=11).pack(
                side=tk.LEFT, expand=True, fill=tk.X, padx=3
            )

        # Middle controls: Left cluster | D-Pad | Right cluster
        ctrl = tk.Frame(body, bg="#22262e")
        ctrl.pack(fill=tk.X, pady=(0, 8))

        left_col = tk.Frame(ctrl, bg="#22262e")
        left_col.pack(side=tk.LEFT, fill=tk.Y, padx=(0, 6))
        self._make_dm5_button(left_col, "REC\n[R]", "REC", bg="#a62c2b", fg="#fff", width=9, height=2).pack(pady=3)
        self._make_dm5_button(left_col, "STOP\n[Esc]", "STOP", bg="#3b4252", width=9, height=2).pack(pady=3)
        self._make_dm5_button(left_col, "ERASE\n[E]", "ERASE", bg="#3b4252", width=9).pack(pady=3)

        dpad = tk.Frame(ctrl, bg="#22262e")
        dpad.pack(side=tk.LEFT, expand=True, padx=4)
        self._make_dm5_button(dpad, "▲\nUP", "UP", bg="#3b4252", width=7).grid(row=0, column=1, pady=2)
        self._make_dm5_button(dpad, "◄\nLEFT", "LEFT", bg="#3b4252", width=7).grid(row=1, column=0, padx=2)
        self._make_dm5_button(dpad, "OK\nPLAY", "OK", bg="#4c566a", fg="#a3e635", width=7).grid(row=1, column=1, padx=2)
        self._make_dm5_button(dpad, "►\nRIGHT", "RIGHT", bg="#3b4252", width=7).grid(row=1, column=2, padx=2)
        self._make_dm5_button(dpad, "▼\nDOWN", "DOWN", bg="#3b4252", width=7).grid(row=2, column=1, pady=2)

        right_col = tk.Frame(ctrl, bg="#22262e")
        right_col.pack(side=tk.RIGHT, fill=tk.Y, padx=(6, 0))
        self._make_dm5_button(right_col, "MENU\n[M]", "MENU", bg="#3b4252", width=9, height=2).pack(pady=3)
        self._make_dm5_button(right_col, "LIST\n[L]", "LIST", bg="#3b4252", width=9, height=2).pack(pady=3)
        self._make_dm5_button(right_col, "VOICE\n[V]", "VOICE", bg="#3b4252", width=9).pack(pady=3)

        # Switches, audio controls & tools
        bar = tk.Frame(body, bg="#22262e")
        bar.pack(fill=tk.X, pady=(4, 4))
        self.btn_hold = tk.Button(
            bar, text="HOLD: OFF", command=self._toggle_hold,
            bg="#2e3440", fg="#d8dee9", relief=tk.FLAT, padx=6, pady=3
        )
        self.btn_hold.pack(side=tk.LEFT, padx=2)
        self.btn_mute = tk.Button(
            bar, text="AUDIO: ON" if self.player.available else "AUDIO: N/A",
            command=self._toggle_mute, bg="#2e3440", fg="#a3e635", relief=tk.FLAT, padx=6, pady=3
        )
        self.btn_mute.pack(side=tk.LEFT, padx=2)
        self.vol_var = tk.DoubleVar(value=0.85)
        ttk.Scale(bar, from_=0.0, to=1.0, variable=self.vol_var, command=self._on_vol, length=80).pack(
            side=tk.LEFT, padx=4
        )
        tk.Button(
            bar, text="PNG", command=self._save_png,
            bg="#2e3440", fg="#d8dee9", relief=tk.FLAT, padx=6, pady=3
        ).pack(side=tk.RIGHT, padx=2)
        self.btn_console = tk.Button(
            bar, text="Shell ▸", command=self._toggle_console,
            bg="#2e3440", fg="#88c0d0", relief=tk.FLAT, padx=6, pady=3
        )
        self.btn_console.pack(side=tk.RIGHT, padx=2)

        # Footer boot slot switcher (only active when dm5-ui owns the QEMU process)
        boot_bar = tk.Frame(body, bg="#22262e")
        boot_bar.pack(fill=tk.X, pady=(2, 2))
        tk.Label(
            boot_bar, text="BOOT:", fg="#9aa4b2", bg="#22262e",
            font=("Segoe UI", 8, "bold"),
        ).pack(side=tk.LEFT, padx=(0, 4))
        self.btn_slot1 = tk.Button(
            boot_bar, text="Slot 1 (Stock)", command=lambda: self._reboot_to_slot(1),
            bg="#2e3440", fg="#d8dee9", relief=tk.FLAT, padx=8, pady=2,
            font=("Segoe UI", 8, "bold"),
            state=tk.NORMAL if self.owns_qemu else tk.DISABLED,
        )
        self.btn_slot1.pack(side=tk.LEFT, padx=2)
        self.btn_slot2 = tk.Button(
            boot_bar, text="Slot 2 (Folder Mode)", command=lambda: self._reboot_to_slot(2),
            bg="#2e3440", fg="#d8dee9", relief=tk.FLAT, padx=8, pady=2,
            font=("Segoe UI", 8, "bold"),
            state=tk.NORMAL if self.owns_qemu else tk.DISABLED,
        )
        self.btn_slot2.pack(side=tk.LEFT, padx=2)
        self._update_slot_indicators()

        # Footer status line
        self.lbl_status = tk.Label(
            body,
            text="Connecting...",
            fg="#9aa4b2",
            bg="#22262e",
            font=("Consolas", 8),
            anchor=tk.W,
        )
        self.lbl_status.pack(fill=tk.X, pady=(4, 0))

        # Collapsible UART0 Debug Console Drawer (right column)
        self.console_frame = tk.Frame(outer, bg="#1e222a", bd=2, relief=tk.RIDGE, padx=8, pady=8)
        tk.Label(
            self.console_frame, text="DM-5 UART0 Debug Shell", fg="#88c0d0",
            bg="#1e222a", font=("Segoe UI", 10, "bold")
        ).pack(anchor=tk.W, pady=(0, 4))
        self.txt_uart = scrolledtext.ScrolledText(
            self.console_frame, width=48, height=34, bg="#111318", fg="#d8dee9",
            font=("Consolas", 9), insertbackground="#d8dee9"
        )
        self.txt_uart.pack(fill=tk.BOTH, expand=True)
        cmd_row = tk.Frame(self.console_frame, bg="#1e222a")
        cmd_row.pack(fill=tk.X, pady=(6, 0))
        self.ent_cmd = tk.Entry(cmd_row, bg="#111318", fg="#eceff4", insertbackground="#eceff4", font=("Consolas", 9))
        self.ent_cmd.pack(side=tk.LEFT, fill=tk.X, expand=True, padx=(0, 4))
        self.ent_cmd.bind("<Return>", self._send_shell_cmd)
        tk.Button(
            cmd_row, text="Send", command=self._send_shell_cmd,
            bg="#3b4252", fg="#eceff4", relief=tk.FLAT, padx=8
        ).pack(side=tk.RIGHT)

    def _make_dm5_button(
        self, parent: tk.Widget, label: str, key_name: str,
        bg: str = "#3b4252", fg: str = "#eceff4", width: int = 8, height: int = 1
    ) -> tk.Button:
        btn = tk.Button(
            parent, text=label, bg=bg, fg=fg, activebackground="#5e81ac", activeforeground="#fff",
            relief=tk.RAISED, bd=1, width=width, height=height, font=("Segoe UI", 8, "bold")
        )
        btn.bind("<ButtonPress-1>", lambda _e, k=key_name: self._send_key(k, True))
        btn.bind("<ButtonRelease-1>", lambda _e, k=key_name: self._send_key(k, False))
        return btn

    def _bind_keyboard(self) -> None:
        self.root.bind("<KeyPress>", self._on_key_press)
        self.root.bind("<KeyRelease>", self._on_key_release)
        self.root.bind("<FocusOut>", self._on_focus_out)

    def _on_focus_out(self, _event: tk.Event) -> None:
        # Release any keys still held when window loses focus so none stay stuck
        for ks in list(self._pressed_keysym):
            self._pressed_keysym.discard(ks)
            if ks in self.key_bindings:
                self._send_key(self.key_bindings[ks], False)

    def _on_key_press(self, event: tk.Event) -> None:
        if self.root.focus_get() is self.ent_cmd:
            return
        ks = event.keysym
        if ks in self._pressed_keysym:
            return
        self._pressed_keysym.add(ks)
        if ks in self.key_bindings:
            self._send_key(self.key_bindings[ks], True)
        elif ks in self.switch_bindings:
            sw = self.switch_bindings[ks]
            if sw == "hold":
                self._toggle_hold()
            elif sw == "power":
                self._power_state = not self._power_state
                self._input_q.put(("switch", ("power", self._power_state)))

    def _on_key_release(self, event: tk.Event) -> None:
        ks = event.keysym
        if ks not in self._pressed_keysym:
            return
        self._pressed_keysym.discard(ks)
        if self.root.focus_get() is self.ent_cmd:
            return
        if ks in self.key_bindings:
            self._send_key(self.key_bindings[ks], False)

    def _send_key(self, key_name: str, down: bool) -> None:
        # FIFO queue guarantees key_down and key_up never reorder
        self._input_q.put(("key", (key_name, down)))

    def _update_slot_indicators(self) -> None:
        if self._active_slot == 2:
            self.root.title("Olympus DM-5 Emulator [Slot 2: Folder Mode]")
            self.btn_slot1.configure(bg="#2e3440", fg="#d8dee9")
            self.btn_slot2.configure(bg="#5e81ac", fg="#ffffff")
        elif self._active_slot == 1:
            self.root.title("Olympus DM-5 Emulator [Slot 1: Stock]")
            self.btn_slot1.configure(bg="#5e81ac", fg="#ffffff")
            self.btn_slot2.configure(bg="#2e3440", fg="#d8dee9")
        else:
            self.root.title("Olympus DM-5 Emulator")
            self.btn_slot1.configure(bg="#2e3440", fg="#d8dee9")
            self.btn_slot2.configure(bg="#2e3440", fg="#d8dee9")

    def _reboot_to_slot(self, slot: int) -> None:
        if not self.owns_qemu or self._rebooting:
            return
        cfg = _resolve_slot_launch_cfg(slot, self._base_cfg)
        fw_path: Path = cfg["fw_path"]
        if not fw_path.exists():
            self._reboot_status = f"Missing firmware: {fw_path.name}"
            return
        if slot == 2 and cfg["emmc_path"] is None:
            self._reboot_status = f"Missing eMMC image: {_default_slot2_emmc().name}"
            return

        self._rebooting = True
        self._reboot_status = f"Rebooting into Slot {slot}..."
        self.btn_slot1.configure(state=tk.DISABLED)
        self.btn_slot2.configure(state=tk.DISABLED)
        # Drain any queued keys so nothing stale fires into the new boot
        while not self._input_q.empty():
            try:
                self._input_q.get_nowait()
            except queue.Empty:
                break

        def _do_reboot() -> None:
            try:
                self.player.flush_if_stale(0.0)
                self.emu.close(terminate=True)
                self.emu.uart.read_all(clear=True)
                self.emu.launch(
                    fw_path=cfg["fw_path"],
                    emmc_path=cfg["emmc_path"],
                    sd_path=cfg["sd_path"],
                    boot_mode=cfg["boot_mode"],
                    boot_key=cfg["boot_key"],
                )
                with self._lock:
                    self._launch_cfg = cfg
                    self._active_slot = slot
                    self._latest_fb_hash = None
                    self._latest_rgba = None
                    self._frame_dirty = False
                    self._latest_status = {}
                    self._speed_ticks0 = None
                    self._uart_reset_pending = True
                    self._reboot_status = None
            except Exception as exc:
                with self._lock:
                    self._reboot_status = f"Reboot failed: {exc}"
            finally:
                self._rebooting = False
                self.root.after(0, self._finish_reboot_ui)

        threading.Thread(target=_do_reboot, daemon=True).start()

    def _finish_reboot_ui(self) -> None:
        if getattr(self, "_uart_reset_pending", False):
            self._uart_reset_pending = False
            self._uart_cursor = 0
            self.txt_uart.delete("1.0", tk.END)
            blank = Image.new("RGBA", (self.lcd_w, self.lcd_h), (0, 0, 0, 255))
            self._photo = ImageTk.PhotoImage(blank)
            self.canvas.itemconfigure(self._img_id, image=self._photo)
        self._update_slot_indicators()
        if self.owns_qemu:
            self.btn_slot1.configure(state=tk.NORMAL)
            self.btn_slot2.configure(state=tk.NORMAL)

    def _input_worker(self) -> None:
        while not self._stop.is_set():
            try:
                kind, payload = self._input_q.get(timeout=0.1)
            except queue.Empty:
                continue
            if self._rebooting:
                continue
            try:
                if kind == "key":
                    self.emu.key_event(payload[0], payload[1])
                elif kind == "switch":
                    self.emu.set_switch(payload[0], payload[1])
            except Exception:
                pass

    def _toggle_hold(self) -> None:
        self._hold_state = not self._hold_state
        self.btn_hold.configure(
            text=f"HOLD: {'ON' if self._hold_state else 'OFF'}",
            fg="#ebcb8b" if self._hold_state else "#d8dee9",
        )
        self._input_q.put(("switch", ("hold", self._hold_state)))

    def _toggle_mute(self) -> None:
        self.player.muted = not self.player.muted
        self.btn_mute.configure(
            text="AUDIO: MUTE" if self.player.muted else "AUDIO: ON",
            fg="#bf616a" if self.player.muted else "#a3e635",
        )

    def _on_vol(self, val: str) -> None:
        self.player.set_volume(float(val))

    def _toggle_console(self) -> None:
        self._console_visible = not self._console_visible
        if self._console_visible:
            self.console_frame.pack(side=tk.RIGHT, fill=tk.BOTH, expand=True, padx=(10, 0))
            self.btn_console.configure(text="Shell ▾")
        else:
            self.console_frame.pack_forget()
            self.btn_console.configure(text="Shell ▸")

    def _send_shell_cmd(self, _event: Optional[tk.Event] = None) -> None:
        cmd = self.ent_cmd.get().strip()
        if not cmd:
            return
        self.ent_cmd.delete(0, tk.END)
        threading.Thread(target=self.emu.uart.send, args=(cmd + "\r\n",), daemon=True).start()

    def _save_png(self) -> None:
        path = filedialog.asksaveasfilename(
            defaultextension=".png", filetypes=[("PNG image", "*.png")], initialfile="dm5_screen.png"
        )
        if path:
            threading.Thread(target=self.emu.save_screenshot, args=(Path(path),), daemon=True).start()

    def _poll_loop(self) -> None:
        """Background thread polling PCM audio (~65 Hz) and dirty-checked LCD frames (~33 Hz)."""
        tick = 0
        while not self._stop.is_set():
            if self._rebooting:
                time.sleep(0.05)
                continue
            t0 = time.monotonic()
            try:
                # Drain all pending audio chunks to keep real-time playback smooth
                got_audio = False
                for _ in range(4):
                    pcm, sr, ch, _ = self.emu.audio_drain()
                    if pcm:
                        got_audio = True
                        self.player.write(pcm, sample_rate=sr, channels=ch)
                    if len(pcm) < 65536:
                        break
                if not got_audio:
                    self.player.flush_if_stale(0.045)

                # Fetch framebuffer only when changed (~33 Hz check, ~0.15ms when static)
                if tick % 2 == 0:
                    w, h, rgba, fb_hash, _ = self.emu.screen_raw_if_changed(self._latest_fb_hash)
                    self._latest_fb_hash = fb_hash
                    st = self._latest_status
                    if tick % 16 == 0:
                        st = self.emu.status()
                    with self._lock:
                        self._latest_w = w
                        self._latest_h = h
                        if rgba is not None:
                            self._latest_rgba = rgba
                            self._frame_dirty = True
                        self._latest_status = st
                        self._frame_count += 1
                tick += 1
            except Exception:
                time.sleep(0.1)
            elapsed = time.monotonic() - t0
            if elapsed < 0.015:
                time.sleep(0.015 - elapsed)

    def _ui_refresh(self) -> None:
        if self._stop.is_set():
            return
        with self._lock:
            dirty = self._frame_dirty
            rgba = self._latest_rgba if dirty else None
            self._frame_dirty = False
            w, h = self._latest_w, self._latest_h
            st = dict(self._latest_status)
            fc = self._frame_count

        if dirty and rgba and len(rgba) == w * h * 4:
            img = Image.frombytes("RGBA", (w, h), rgba)
            if self.scale != 1:
                img = img.resize((w * self.scale, h * self.scale), Image.NEAREST)
            self._photo = ImageTk.PhotoImage(img)
            self.canvas.itemconfigure(self._img_id, image=self._photo)

        now = time.monotonic()
        ticks = int(st.get("ticks", 0))
        if now - self._fps_t0 >= 1.0:
            self._fps = fc / (now - self._fps_t0)
            self._fps_t0 = now
            with self._lock:
                self._frame_count = 0
            if self._speed_ticks0 is not None and ticks >= self._speed_ticks0:
                dt = now - self._speed_t0
                if dt > 0.2:
                    self._speed_x = (ticks - self._speed_ticks0) / (dt * 1000.0)
            self._speed_t0 = now
            self._speed_ticks0 = ticks

        leds = int(st.get("leds", 0))
        self.lbl_rec_led.configure(fg="#ff4d4f" if (leds & 1) else "#4c566a")
        self.lbl_play_led.configure(fg="#a3e635" if (leds & 2) else "#4c566a")

        if self._reboot_status:
            self.lbl_status.configure(text=self._reboot_status)
        else:
            audio_kb = int(st.get("audio_bytes", 0)) // 1024
            slot_tag = f"Slot {self._active_slot} | " if self._active_slot in (1, 2) else ""
            self.lbl_status.configure(
                text=f"{slot_tag}LCD {w}x{h} | {self._fps:4.1f} Hz | {self._speed_x:.2f}x | ticks {ticks} | audio {audio_kb} KB"
            )

        # Append any new UART0 log output to the shell drawer
        if not self._rebooting:
            uart_txt = self.emu.uart.read_all()
            if len(uart_txt) > self._uart_cursor:
                delta = uart_txt[self._uart_cursor :]
                self._uart_cursor = len(uart_txt)
                self.txt_uart.insert(tk.END, delta)
                self.txt_uart.see(tk.END)

        self.root.after(30, self._ui_refresh)

    def _on_close(self) -> None:
        self._stop.set()
        self.player.close()
        self.emu.close(terminate=self.owns_qemu)
        self.root.destroy()


def main(argv: Optional[list[str]] = None) -> int:
    ap = argparse.ArgumentParser(prog="dm5-ui", description="Olympus DM-5 Emulator Desktop UI")
    ap.add_argument("--connect", action="store_true", help="Attach to already-running DM-5 emulator")
    ap.add_argument(
        "--slot1", action="store_true",
        help="Boot unmodified stock Slot 1 instead of the default Slot 2 (Folder Mode)",
    )
    ap.add_argument(
        "--slot2", action="store_true",
        help="Boot dual-boot Slot 2 (Folder Mode; default when Slot 2 images exist in build/)",
    )
    ap.add_argument("--fw", type=Path, default=None, help="DM-5 firmware binary (stock or dual-boot)")
    ap.add_argument("--emmc", type=Path, default=None, help="Virtual eMMC raw disk image")
    ap.add_argument("--sd", type=Path, default=None, help="Optional raw FAT32 microSD image attached to SDHI0 (D:)")
    ap.add_argument("--boot-mode", choices=["sdram", "sram"], default=None, help="Boot mode (use 'sram' for dual-boot)")
    ap.add_argument("--boot-key", default=None, help="Key held at reset (e.g. F1 for Slot 1 recovery on Folder Mode image)")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--qmp-port", type=int, default=DEFAULT_QMP_PORT)
    ap.add_argument("--uart-port", type=int, default=DEFAULT_UART_PORT)
    ap.add_argument("--ctl-port", type=int, default=DEFAULT_CTL_PORT)
    ap.add_argument("--scale", type=int, default=2, choices=[1, 2, 3], help="LCD integer scale factor")
    ap.add_argument("--keymap", type=Path, default=None, help="Custom keymap.json path")
    args = ap.parse_args(argv)

    explicit_launch = any(
        x is not None for x in (args.fw, args.emmc, args.boot_mode, args.boot_key)
    )
    has_slot2 = _default_slot2_fw().exists() and _default_slot2_emmc().exists()
    use_slot2 = (args.slot2 or (not args.slot1 and not explicit_launch and has_slot2))

    sd_path = args.sd
    if sd_path is None and (use_slot2 or (args.slot1 and has_slot2)) and _default_sd().exists():
        sd_path = _default_sd()

    base_cfg: Dict[str, Any] = {
        "stock_fw": _default_fw(),
        "stock_emmc": _default_emmc(),
        "slot2_fw": args.fw if (use_slot2 and args.fw is not None) else _default_slot2_fw(),
        "slot2_emmc": args.emmc if (use_slot2 and args.emmc is not None) else _default_slot2_emmc(),
        "sd_path": sd_path,
        "use_dualboot_for_slot1": True,
    }

    emu = DM5Emulator(
        host=args.host,
        qmp_port=args.qmp_port,
        uart_port=args.uart_port,
        ctl_port=args.ctl_port,
    )
    owns_qemu = False
    launch_cfg: Dict[str, Any] = {}
    if args.connect:
        emu.connect_existing()
    else:
        if args.slot1 and not explicit_launch:
            launch_cfg = _resolve_slot_launch_cfg(1, base_cfg)
        elif use_slot2:
            launch_cfg = _resolve_slot_launch_cfg(2, base_cfg)
            if args.boot_mode is not None:
                launch_cfg["boot_mode"] = args.boot_mode
            if args.boot_key is not None:
                launch_cfg["boot_key"] = args.boot_key
                if args.boot_key.upper() == "F1":
                    launch_cfg["slot"] = 1
        else:
            fw = args.fw or _default_fw()
            emmc = args.emmc or _default_emmc()
            boot_mode = args.boot_mode or "sdram"
            boot_key = args.boot_key
            slot = 1
            if boot_mode == "sram" and not boot_key:
                slot = 2
            launch_cfg = {
                "slot": slot,
                "fw_path": fw,
                "emmc_path": emmc,
                "sd_path": sd_path,
                "boot_mode": boot_mode,
                "boot_key": boot_key,
            }

        emu.launch(
            fw_path=launch_cfg["fw_path"],
            emmc_path=launch_cfg["emmc_path"],
            sd_path=launch_cfg["sd_path"],
            boot_mode=launch_cfg["boot_mode"],
            boot_key=launch_cfg["boot_key"],
        )
        owns_qemu = True

    root = tk.Tk()
    DM5DesktopUI(
        root=root,
        emu=emu,
        owns_qemu=owns_qemu,
        scale=args.scale,
        keymap_path=args.keymap,
        launch_cfg=launch_cfg,
        base_cfg=base_cfg,
    )
    root.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
