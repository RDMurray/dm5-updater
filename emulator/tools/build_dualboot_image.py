#!/usr/bin/env python3
"""
Build a dual-boot Olympus DM-5 firmware image (`t2020_firm.bin`) for Partition 1.

Layout inside internal eMMC Partition 1 (starts at LBA 1, max 137,086 sectors = 70,188,032 B):
  - 0x00000000 .. 0x00000FFF (LBA 1..8, 4 KiB):
      Patched Stage-1 SRAM bootloader. Hooks `boot_load_sdram_image` at 0xA0000D64
      with a fail-safe 2-phase active-low keypad scan in the free 0x0DAC..0x0FFF tail.
      If the trigger button (default: F1 = GIO 85 row / GIO 7 col) is NOT cleanly held,
      or if Slot 2 fails magic/bounds/checksum verification, it restores CHG/GIO state
      and falls straight back into the unmodified stock Slot-1 boot path.
  - 0x00001000 .. 0x00DF140B (LBA 9..28,554, 14,615,564 B):
      Slot 1: Unmodified stock DM-5 v1.51 SDRAM image.
  - 0x00DF140C .. 0x00FFFFFF:
      Zero padding to the 16 MiB boundary.
  - 0x01000000 .. 0x010001FF (LBA 32,769 = 0x8001, 512 B):
      Slot 2 `DM5B` header (magic, payload size, load address, entry point, 32-bit word sum).
  - 0x01000200 .. end (LBA 32,770..):
      Slot 2 payload (by default, a clone of DM-5 v1.51 with version patched to `Ver 1.520`
      and UART0 banner `110920-02` for unmistakable dual-boot verification).

Pure Python (standard library only), zero external toolchain dependencies.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
from pathlib import Path
from typing import Dict, List, Optional, Tuple

V151_SIZE = 14619660
V151_SHA256 = "d61c30b2bd1973f9ae43f72286cad16d26bb79fbfaa09bf3d64e9306ebcd640b"

SECTOR_SIZE = 512
PART1_MAX_SECTORS = 137086
PART1_MAX_BYTES = PART1_MAX_SECTORS * SECTOR_SIZE  # 70,188,032 bytes (before Partition 2 at LBA 137,088)

SLOT2_OFFSET = 0x01000000  # 16 MiB file offset -> eMMC LBA 32,769 (0x8001)
SLOT2_HDR_LBA = 1 + (SLOT2_OFFSET // SECTOR_SIZE)  # 0x8001 (32,769)
SLOT2_PAYLOAD_LBA = SLOT2_HDR_LBA + 1              # 0x8002 (32,770)

DM5B_MAGIC = 0x42354D44  # "DM5B" little-endian
DEFAULT_LOAD_ADDR = 0x30000000
DEFAULT_ENTRY_ADDR = 0x30000000
MAX_SLOT2_PAYLOAD = 0x03000000  # 48 MiB (fits in SDRAM and Partition 1)

SRAM_BASE = 0xA0000000
HOOK_ADDR = 0xA0000D64          # Original instruction: cmp r12, #0 (0xE35C0000)
HOOK_RESUME_ADDR = 0xA0000D68   # Next instruction in stock boot_load_sdram_image
HOOK_EXIT_ADDR = 0xA0000D88     # Stock boot_load_sdram_image exit tail
EMMC_READ_FN = 0xA0000C1C       # FUN_a0000c1c(lba_or_off, dst, size_minus_1)
STUB_PATCH_ADDR = 0xA0000DAC    # Start of 596-byte zero tail (0x0DAC..0x0FFF)
STUB_END_ADDR = 0xA0001000

# Verified v1.51 file offsets for the three "Ver 1.510" strings and UART0 banner "110920-01"
V151_VERSION_OFFSETS = (
    0x050998,  # VA 0x3004F998: System Info LCD screen & Voice Guidance TTS (FUN_3004f5c0/f71a)
    0x074E48,  # VA 0x30073E48: Service/Factory Info screen (FUN_30073bec)
    0x1C5824,  # VA 0x301C4824: USB SCSI E0 BE version query
)
V151_BANNER_OFFSET = 0x008EA0  # VA 0x30007EA0: UART0 "*** Olympus Imaging build 110920-01 ***"

# Verified DM-5 4x3 hardware keypad matrix (from FUN_3002ed1c, FUN_301a9ea2, FUN_30207ecc, FUN_3004f8ee)
# Rows: 86 (bank2 bit22), 108 (bank3 bit12), 109 (bank3 bit13), 85 (bank2 bit21)
# Cols: 7 (bank0 bit7), 3 (bank0 bit3), 2 (bank0 bit2)
KEY_MATRIX: Dict[str, Tuple[int, int]] = {
    "VOICE": (86, 3),
    "F3":    (86, 2),
    "UP":    (108, 7),
    "DOWN":  (108, 3),
    "RIGHT": (108, 2),
    "LEFT":  (109, 7),
    "STOP":  (109, 3),
    "OK":    (109, 2),
    "F1":    (85, 7),
    "F2":    (85, 3),
    "REC":   (85, 2),
}


# --- Device profiles -------------------------------------------------------
# DM5 values are the historical module constants above (unchanged defaults).
# LS-100 values verified in REPORT-LS100-A/B: 600-byte zero tail 0xDA8..0xFFF,
# hook cmp r12,#0 at 0xD60, eMMC read fn 0xA0000C18, entry 0x300000CC,
# p0 cap 130,945 sectors, slot-2 header LBA 32,769 (same 16 MiB offset).
# LS-100 key names are not in firmware; matrix positions are named by pin
# pair, with "F1" kept as the inferred DM5-analog trigger (row 85/col 7,
# unconfirmed on hardware).
LS100_KEY_MATRIX: Dict[str, Tuple[int, int]] = {
    "F1": (85, 7),
    **{f"R{r}C{c}": (r, c) for r in (86, 108, 109, 85, 111) for c in (7, 3, 2, 8)},
}
DEVICES: Dict[str, dict] = {
    "dm5": dict(
        part1_max_bytes=PART1_MAX_BYTES, magic=DM5B_MAGIC,
        hook_addr=HOOK_ADDR, hook_resume_addr=HOOK_RESUME_ADDR,
        hook_exit_addr=HOOK_EXIT_ADDR, emmc_read_fn=EMMC_READ_FN,
        stub_patch_addr=STUB_PATCH_ADDR, stub_end_addr=STUB_END_ADDR,
        key_matrix=KEY_MATRIX, cols=(7, 3, 2),
        default_entry_addr=DEFAULT_ENTRY_ADDR,
        stock_size=V151_SIZE, stock_sha256=V151_SHA256,
        stock_label="DM-5 v1.51", clone_patch=True,
    ),
    "ls100": dict(
        part1_max_bytes=130945 * SECTOR_SIZE, magic=0x4231534C,  # "LS1B"
        hook_addr=0xA0000D60, hook_resume_addr=0xA0000D64,
        hook_exit_addr=0xA0000D84, emmc_read_fn=0xA0000C18,
        stub_patch_addr=0xA0000DA8, stub_end_addr=0xA0001000,
        key_matrix=LS100_KEY_MATRIX, cols=(7, 3, 2, 8),
        default_entry_addr=0x300000CC,
        stock_size=16438284,
        stock_sha256="8be8db7e95d83dd65db5b75323a2a1165bfe4de945bfc69aa646fecd1700baa3",
        stock_label="LS-100 v1.40", clone_patch=False,
    ),
}

def _device(name: str) -> dict:
    try:
        return DEVICES[name.lower()]
    except KeyError:
        raise ValueError(f"Unknown device {name!r}; valid: {sorted(DEVICES)}")

def _gio_pin_regs(pin: int) -> Dict[str, int]:
    """Return CHG PINSEL/PULL and GIO E1/E0/OL-or-OH offsets & masks for an EM1-D512 GIO pin."""
    if not (0 <= pin < 128):
        raise ValueError(f"Invalid GIO pin: {pin}")
    pinsel_off = 0x200 + (pin // 16) * 4
    pinsel_shift = (pin % 16) * 2
    pull_off = 0x300 + (pin // 8) * 4
    pull_shift = (pin % 8) * 4

    bank = pin // 32
    bit = pin % 32
    bank_base = 0x200 if bank == 3 else (bank * 0x40)
    e1_off = bank_base + 0x00
    e0_off = bank_base + 0x04
    if bit < 16:
        out_off = bank_base + 0x08  # GIO_OL
        out_bit = bit
    else:
        out_off = bank_base + 0x0C  # GIO_OH
        out_bit = bit - 16

    return {
        "pinsel_off": pinsel_off,
        "pinsel_mask": 0x3 << pinsel_shift,
        "pull_off": pull_off,
        "pull_mask": 0xF << pull_shift,
        "pull_out_val": 0x1 << pull_shift,
        "e1_off": e1_off,
        "e0_off": e0_off,
        "out_off": out_off,
        "gio_bit": 1 << bit,
        "out_high": (1 << (out_bit + 16)) | (1 << out_bit),
        "out_low": (1 << (out_bit + 16)),
    }


class ArmAssembler:
    """Minimal deterministic ARMv6 (32-bit ARM) assembler with deduplicated literal pool."""

    AL = 0xE
    EQ = 0x0
    NE = 0x1
    LO = 0x3
    HI = 0x8

    def __init__(self, base_addr: int):
        self.base = base_addr
        self.words: List[int] = []
        self.labels: Dict[str, int] = {}
        self.branch_fixups: List[Tuple[int, int, bool, str]] = []  # (idx, cond, link, label)
        self.ldr_fixups: List[Tuple[int, int, int, int]] = []      # (idx, cond, rd, literal_val)

    @property
    def pc(self) -> int:
        return self.base + len(self.words) * 4

    def label(self, name: str) -> None:
        if name in self.labels:
            raise ValueError(f"Duplicate label: {name}")
        self.labels[name] = self.pc

    def emit(self, word: int) -> None:
        self.words.append(word & 0xFFFFFFFF)

    @staticmethod
    def _encode_imm12(val: int) -> int:
        val &= 0xFFFFFFFF
        for ror in range(0, 32, 2):
            rot = ((val << ror) | (val >> (32 - ror))) & 0xFFFFFFFF if ror else val
            if rot <= 0xFF:
                return ((ror // 2) << 8) | rot
        raise ValueError(f"Value 0x{val:08x} cannot be encoded as ARM imm12")

    def push(self, reg_mask: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x092D0000 | (reg_mask & 0xFFFF))

    def pop(self, reg_mask: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x08BD0000 | (reg_mask & 0xFFFF))

    def mov_imm(self, rd: int, imm: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x03A00000 | (rd << 12) | self._encode_imm12(imm))

    def mov_reg(self, rd: int, rm: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x01A00000 | (rd << 12) | rm)

    def lsl_imm(self, rd: int, rm: int, shift: int, cond: int = AL) -> None:
        assert 0 <= shift < 32
        self.emit((cond << 28) | 0x01A00000 | (rd << 12) | (shift << 7) | rm)

    def add_imm(self, rd: int, rn: int, imm: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x02800000 | (rn << 16) | (rd << 12) | self._encode_imm12(imm))

    def add_reg(self, rd: int, rn: int, rm: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x00800000 | (rn << 16) | (rd << 12) | rm)

    def sub_imm(self, rd: int, rn: int, imm: int, s: bool = False, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x02400000 | (int(s) << 20) | (rn << 16) | (rd << 12) | self._encode_imm12(imm))

    def and_imm(self, rd: int, rn: int, imm: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x02000000 | (rn << 16) | (rd << 12) | self._encode_imm12(imm))

    def bic_imm(self, rd: int, rn: int, imm: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x03C00000 | (rn << 16) | (rd << 12) | self._encode_imm12(imm))

    def bic_reg(self, rd: int, rn: int, rm: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x01C00000 | (rn << 16) | (rd << 12) | rm)

    def orr_reg(self, rd: int, rn: int, rm: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x01800000 | (rn << 16) | (rd << 12) | rm)

    def cmp_imm(self, rn: int, imm: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x03500000 | (rn << 16) | self._encode_imm12(imm))

    def cmp_reg(self, rn: int, rm: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x01500000 | (rn << 16) | rm)

    def tst_imm(self, rn: int, imm: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x03100000 | (rn << 16) | self._encode_imm12(imm))

    def ldr_imm(self, rd: int, rn: int, offset: int = 0, cond: int = AL) -> None:
        u = 1 if offset >= 0 else 0
        off = abs(offset)
        assert off < 0x1000
        self.emit((cond << 28) | 0x05100000 | (u << 23) | (rn << 16) | (rd << 12) | off)

    def ldr_post_inc(self, rd: int, rn: int, offset: int, cond: int = AL) -> None:
        u = 1 if offset >= 0 else 0
        off = abs(offset)
        assert off < 0x1000
        self.emit((cond << 28) | 0x04100000 | (u << 23) | (rn << 16) | (rd << 12) | off)

    def str_imm(self, rd: int, rn: int, offset: int = 0, cond: int = AL) -> None:
        u = 1 if offset >= 0 else 0
        off = abs(offset)
        assert off < 0x1000
        self.emit((cond << 28) | 0x05000000 | (u << 23) | (rn << 16) | (rd << 12) | off)

    def ldr_lit(self, rd: int, val: int, cond: int = AL) -> None:
        self.ldr_fixups.append((len(self.words), cond, rd, val & 0xFFFFFFFF))
        self.emit(0)

    def b_label(self, target: str, cond: int = AL, link: bool = False) -> None:
        self.branch_fixups.append((len(self.words), cond, link, target))
        self.emit(0)

    def b_abs(self, target_addr: int, cond: int = AL, link: bool = False) -> None:
        delta = target_addr - (self.pc + 8)
        assert delta % 4 == 0
        imm24 = (delta >> 2) & 0xFFFFFF
        self.emit((cond << 28) | (0x0B000000 if link else 0x0A000000) | imm24)

    def blx_reg(self, rm: int, cond: int = AL) -> None:
        self.emit((cond << 28) | 0x012FFF30 | rm)

    def assemble(self) -> bytes:
        # Resolve internal branches
        for idx, cond, link, name in self.branch_fixups:
            if name not in self.labels:
                raise KeyError(f"Undefined label: {name}")
            src_pc = self.base + idx * 4 + 8
            delta = self.labels[name] - src_pc
            assert delta % 4 == 0
            imm24 = (delta >> 2) & 0xFFFFFF
            self.words[idx] = (cond << 28) | (0x0B000000 if link else 0x0A000000) | imm24

        # Append deduplicated literal pool and resolve PC-relative loads
        pool_addr_by_val: Dict[int, int] = {}
        for idx, cond, rd, val in self.ldr_fixups:
            if val not in pool_addr_by_val:
                pool_addr_by_val[val] = self.pc
                self.emit(val)
            lit_addr = pool_addr_by_val[val]
            src_pc = self.base + idx * 4 + 8
            delta = lit_addr - src_pc
            assert 0 <= delta < 0x1000, f"Literal out of range: {delta}"
            self.words[idx] = (cond << 28) | 0x059F0000 | (rd << 12) | delta

        return b"".join(struct.pack("<I", w) for w in self.words)


def build_stage1_dualboot_stub(
    trigger_key: str = "F1",
    slot2_hdr_lba: int = SLOT2_HDR_LBA,
    delay_iters: int = 0x1000,
    default_slot: int = 1,
    device: str = "dm5",
) -> bytes:
    """Assemble the Stage-1 dual-boot selector routine placed at 0xA0000DAC.

    default_slot=1: normal boot runs Slot 1 (stock), holding trigger_key boots Slot 2.
    default_slot=2: normal boot runs Slot 2 (custom), holding trigger_key boots Slot 1 (stock).
    In both modes, any Slot-2 header/bounds/checksum error falls back safely to Slot 1.
    """
    if default_slot not in (1, 2):
        raise ValueError(f"Unsupported default_slot={default_slot}; expected 1 or 2")
    dev = _device(device)
    key_matrix = dev["key_matrix"]
    key_name = trigger_key.upper()
    if key_name not in key_matrix:
        raise ValueError(f"Unsupported trigger key '{trigger_key}'. Valid: {sorted(key_matrix)}")
    row_pin, col_pin = key_matrix[key_name]
    row = _gio_pin_regs(row_pin)
    col_bit = 1 << col_pin
    cols = dev["cols"]
    all_cols_mask = 0
    for c in cols:
        all_cols_mask |= 1 << c
    expected_low_cols = all_cols_mask ^ col_bit      # Trigger col LOW, other cols HIGH
    # PINSEL_G000/PULL0 masks for the column pins (all in GIO bank 0, pins < 16)
    cols_pinsel_mask = 0
    cols_pull_mask = 0
    cols_pull_val = 0
    for c in cols:
        cols_pinsel_mask |= 0x3 << (c * 2)
        if c < 8:  # PULL0 nibbles; pin >= 8 lives in PULL1, handled below
            cols_pull_mask |= 0xF << (c * 4)
            cols_pull_val |= 0x5 << (c * 4)
    # PULL register holding the columns: pins 0-7 in PULL0 (0x300),
    # pin 8 in PULL1 (0x304). Handle the second register only if needed.
    extra_cols = [c for c in cols if c >= 8]

    a = ArmAssembler(dev["stub_patch_addr"])

    # Save Boot ROM handoff registers (r3, r12) + work registers (r5..r11)
    # Stack offsets after push {r3, r5..r12}:
    #   [sp+0]=r3, [sp+4]=r5, ..., [sp+32]=r12 (HC flag)
    a.push((1 << 3) | (1 << 5) | (1 << 6) | (1 << 7) | (1 << 8) | (1 << 9) | (1 << 10) | (1 << 11) | (1 << 12))

    # 1. Save & configure CHG pinmux and pull-ups for trigger row + cols (GIO 7, 3, 2)
    a.ldr_lit(5, 0xC0140000)                     # r5 = CHG base
    a.ldr_imm(6, 5, 0x200)                       # r6 = orig PINSEL_G000
    a.ldr_imm(7, 5, row["pinsel_off"])           # r7 = orig PINSEL for row
    a.ldr_imm(8, 5, 0x300)                       # r8 = orig PULL0 (GIO 0..7)
    a.ldr_imm(9, 5, row["pull_off"])             # r9 = orig PULL for row

    # Mux GIO 7, 3, 2 -> GPIO (00) in PINSEL_G000
    a.ldr_lit(0, cols_pinsel_mask)
    a.bic_reg(1, 6, 0)
    a.str_imm(1, 5, 0x200)

    # Mux trigger row pin -> GPIO (00)
    a.ldr_lit(0, row["pinsel_mask"])
    a.bic_reg(1, 7, 0)
    a.str_imm(1, 5, row["pinsel_off"])

    # Enable pull-ups + input buffer (0x5 nibble) on GIO 7, 3, 2 in PULL0
    a.ldr_lit(0, cols_pull_mask & 0xFFFFFFFF)
    a.bic_reg(1, 8, 0)
    a.ldr_lit(0, cols_pull_val & 0xFFFFFFFF)
    a.orr_reg(1, 1, 0)
    a.str_imm(1, 5, 0x300)
    if extra_cols:
        # Save & configure PULL1 (0x304) pull-ups for column pins >= 8;
        # original value stashed in scratch SDRAM (all regs are live).
        a.ldr_imm(11, 5, 0x304)
        a.ldr_lit(0, 0x33F00400)
        a.str_imm(11, 0, 0)
        mask1 = 0
        val1 = 0
        for c in extra_cols:
            mask1 |= 0xF << ((c % 8) * 4)
            val1 |= 0x5 << ((c % 8) * 4)
        a.ldr_lit(0, mask1)
        a.bic_reg(1, 11, 0)
        a.ldr_lit(0, val1)
        a.orr_reg(1, 1, 0)
        a.str_imm(1, 5, 0x304)

    # Configure trigger row pin pull nibble for output mode (0x1)
    a.ldr_lit(0, row["pull_mask"])
    a.bic_reg(1, 9, 0)
    a.ldr_lit(0, row["pull_out_val"])
    a.orr_reg(1, 1, 0)
    a.str_imm(1, 5, row["pull_off"])

    # 2. Fail-safe 2-phase active-low matrix scan via GIO (0xC0050000)
    a.ldr_lit(10, 0xC0050000)                    # r10 = GIO base
    a.ldr_lit(0, row["gio_bit"])
    a.str_imm(0, 10, row["e1_off"])              # Row pin -> output

    # Phase A: Drive row HIGH -> require trigger column reads HIGH (1)
    a.ldr_lit(0, row["out_high"])
    a.str_imm(0, 10, row["out_off"])
    a.mov_imm(2, delay_iters)
    a.label("delay_a")
    a.sub_imm(2, 2, 1, s=True)
    a.b_label("delay_a", cond=ArmAssembler.NE)
    a.ldr_imm(11, 10, 0x10)                      # r11 = GIO0_I (row HIGH)

    # Phase B: Drive row LOW -> require trigger column LOW and other 2 columns HIGH
    a.ldr_lit(0, row["out_low"])
    a.str_imm(0, 10, row["out_off"])
    a.mov_imm(2, delay_iters)
    a.label("delay_b")
    a.sub_imm(2, 2, 1, s=True)
    a.b_label("delay_b", cond=ArmAssembler.NE)
    a.ldr_imm(2, 10, 0x10)                       # r2 = GIO0_I (row LOW)

    # Restore row pin (HIGH -> input) and all saved CHG_PINSEL / CHG_PULL registers
    a.ldr_lit(0, row["out_high"])
    a.str_imm(0, 10, row["out_off"])
    a.ldr_lit(0, row["gio_bit"])
    a.str_imm(0, 10, row["e0_off"])
    a.str_imm(6, 5, 0x200)
    a.str_imm(7, 5, row["pinsel_off"])
    a.str_imm(8, 5, 0x300)
    if extra_cols:
        a.ldr_lit(0, 0x33F00400)
        a.ldr_imm(1, 0, 0)
        a.str_imm(1, 5, 0x304)
    a.str_imm(9, 5, row["pull_off"])

    # Evaluate Phase A & Phase B (defeats GIO stuck at 0x00000000 or 0xFFFFFFFF)
    if default_slot == 1:
        # Boot Slot 2 only when trigger key is cleanly held; otherwise fall back to Slot 1
        a.tst_imm(11, col_bit)
        a.b_label("fallback_stock", cond=ArmAssembler.EQ)
        a.and_imm(2, 2, all_cols_mask)
        a.cmp_imm(2, expected_low_cols)
        a.b_label("fallback_stock", cond=ArmAssembler.NE)
    else:
        # Boot Slot 2 by default; when trigger key is cleanly held, boot stock Slot 1
        a.tst_imm(11, col_bit)
        a.b_label("try_slot2", cond=ArmAssembler.EQ)
        a.and_imm(2, 2, all_cols_mask)
        a.cmp_imm(2, expected_low_cols)
        a.b_label("fallback_stock", cond=ArmAssembler.EQ)
        a.label("try_slot2")

    # 3. Trigger key confirmed held -> read 512-byte DM5B header from Slot 2 into scratch SDRAM
    a.ldr_imm(5, 13, 32)                         # r5 = saved r12 (is_hc)
    a.ldr_lit(0, slot2_hdr_lba)
    a.cmp_imm(5, 0)
    a.lsl_imm(0, 0, 9, cond=ArmAssembler.EQ)     # byte-addressed eMMC if r12 == 0
    a.ldr_lit(6, 0x33F00000)                     # r6 = scratch header buffer in SDRAM
    a.mov_reg(1, 6)
    a.mov_imm(2, 0)                              # (0 >> 9) + 1 = 1 sector (512 bytes)
    a.b_abs(dev["emmc_read_fn"], link=True)
    a.cmp_imm(0, 0)
    a.b_label("fallback_stock", cond=ArmAssembler.NE)

    # Validate DM5B header fields
    a.ldr_imm(0, 6, 0)                           # magic
    a.ldr_lit(1, dev["magic"])
    a.cmp_reg(0, 1)
    a.b_label("fallback_stock", cond=ArmAssembler.NE)

    a.ldr_imm(7, 6, 4)                           # r7 = payload size
    a.cmp_imm(7, 0)
    a.b_label("fallback_stock", cond=ArmAssembler.EQ)
    a.ldr_lit(1, MAX_SLOT2_PAYLOAD)
    a.cmp_reg(7, 1)
    a.b_label("fallback_stock", cond=ArmAssembler.HI)

    a.ldr_imm(8, 6, 8)                           # r8 = load_addr
    a.ldr_imm(9, 6, 12)                          # r9 = entry_addr
    a.ldr_imm(10, 6, 16)                         # r10 = expected 32-bit additive word checksum

    # 4. Read Slot-2 payload from (slot2_hdr_lba + 1) into load_addr
    a.ldr_lit(0, slot2_hdr_lba + 1)
    a.cmp_imm(5, 0)
    a.lsl_imm(0, 0, 9, cond=ArmAssembler.EQ)
    a.mov_reg(1, 8)
    a.sub_imm(2, 7, 1)                           # ((size - 1) >> 9) + 1 sectors
    a.b_abs(dev["emmc_read_fn"], link=True)
    a.cmp_imm(0, 0)
    a.b_label("fallback_stock", cond=ArmAssembler.NE)

    # 5. Verify 32-bit additive word checksum over [load_addr .. align4(load_addr + size))
    a.mov_imm(0, 0)                              # running sum
    a.mov_reg(1, 8)                              # cursor
    a.add_imm(2, 7, 3)
    a.bic_imm(2, 2, 3)
    a.add_reg(2, 8, 2)                           # end cursor
    a.label("cksum_loop")
    a.ldr_post_inc(3, 1, 4)
    a.add_reg(0, 0, 3)
    a.cmp_reg(1, 2)
    a.b_label("cksum_loop", cond=ArmAssembler.LO)
    a.cmp_reg(0, 10)
    a.b_label("fallback_stock", cond=ArmAssembler.NE)

    # 6. Checksum valid -> boot Slot-2 OS!
    a.add_imm(13, 13, 36)                        # drop saved 9 regs
    a.mov_imm(0, 0)
    a.blx_reg(9)
    a.b_abs(dev["hook_exit_addr"])

    # Fallback: restore all registers, run original 0xA0000D64 instruction, resume stock loader
    a.label("fallback_stock")
    a.pop((1 << 3) | (1 << 5) | (1 << 6) | (1 << 7) | (1 << 8) | (1 << 9) | (1 << 10) | (1 << 11) | (1 << 12))
    a.cmp_imm(12, 0)
    a.b_abs(dev["hook_resume_addr"])

    code = a.assemble()
    max_len = dev["stub_end_addr"] - dev["stub_patch_addr"]
    if len(code) > max_len:
        raise RuntimeError(f"Stage-1 dual-boot stub overflow: {len(code)} > {max_len} bytes")
    return code


def word_checksum32(data: bytes) -> int:
    """Compute 32-bit little-endian additive word checksum (zero-padded to 4-byte boundary)."""
    rem = len(data) % 4
    if rem:
        data = data + (b"\x00" * (4 - rem))
    total = 0
    for (w,) in struct.iter_unpack("<I", data):
        total = (total + w) & 0xFFFFFFFF
    return total


def build_dm5b_header(
    payload: bytes,
    load_addr: int = DEFAULT_LOAD_ADDR,
    entry_addr: int = DEFAULT_ENTRY_ADDR,
    flags: int = 0,
    magic: int = DM5B_MAGIC,
) -> bytes:
    """Build 512-byte slot-2 boot header (DM5B magic by default; LS1B for LS-100)."""
    if not payload or len(payload) > MAX_SLOT2_PAYLOAD:
        raise ValueError(f"Slot-2 payload size {len(payload)} out of bounds (1..{MAX_SLOT2_PAYLOAD})")
    cksum = word_checksum32(payload)
    hdr = bytearray(SECTOR_SIZE)
    struct.pack_into("<6I", hdr, 0, magic, len(payload), load_addr, entry_addr, cksum, flags)
    return bytes(hdr)


def make_cloned_v151_slot2(
    stock_fw: bytes,
    version_tag: str = "1.52",
    banner_tag: str = "110920-02",
) -> bytes:
    """Clone stock v1.51 SDRAM image [0x1000:] with patched version & UART0 banner strings."""
    if len(version_tag) != 4 or not version_tag.isascii():
        raise ValueError("version_tag must be 4 ASCII chars (e.g. '1.52')")
    if len(banner_tag) != 9 or not banner_tag.isascii():
        raise ValueError("banner_tag must be 9 ASCII chars (e.g. '110920-02')")

    buf = bytearray(stock_fw[0x1000:])
    new_ver = f"Ver {version_tag}0".encode("ascii")
    for file_off in V151_VERSION_OFFSETS:
        sdram_off = file_off - 0x1000
        orig = bytes(buf[sdram_off : sdram_off + 9])
        if orig != b"Ver 1.510":
            raise ValueError(f"Expected 'Ver 1.510' at file offset 0x{file_off:x}, got {orig!r}")
        buf[sdram_off : sdram_off + 9] = new_ver

    banner_sdram_off = V151_BANNER_OFFSET - 0x1000
    orig_banner = bytes(buf[banner_sdram_off : banner_sdram_off + 9])
    if orig_banner != b"110920-01":
        raise ValueError(f"Expected '110920-01' at file offset 0x{V151_BANNER_OFFSET:x}, got {orig_banner!r}")
    buf[banner_sdram_off : banner_sdram_off + 9] = banner_tag.encode("ascii")
    return bytes(buf)


def build_dualboot_firmware(
    stock_fw_path: Path,
    output_path: Path,
    slot2_bin_path: Optional[Path] = None,
    trigger_key: str = "F1",
    clone_version: str = "1.52",
    clone_banner: str = "110920-02",
    load_addr: int = DEFAULT_LOAD_ADDR,
    entry_addr: Optional[int] = None,
    delay_iters: int = 0x1000,
    default_slot: int = 1,
    device: str = "dm5",
) -> dict:
    """Assemble and write the complete combined dual-boot firmware image."""
    dev = _device(device)
    if entry_addr is None:
        entry_addr = dev["default_entry_addr"]
    stock_fw = stock_fw_path.read_bytes()
    stock_sha = hashlib.sha256(stock_fw).hexdigest()
    if len(stock_fw) != dev["stock_size"] or stock_sha != dev["stock_sha256"]:
        raise ValueError(
            f"Stock firmware mismatch: expected {dev['stock_label']} "
            f"({dev['stock_size']} B, {dev['stock_sha256']}), "
            f"got ({len(stock_fw)} B, {stock_sha})"
        )

    # Verify hook site & zero tail in stock Stage-1 stub before patching
    hook_off = dev["hook_addr"] - SRAM_BASE
    orig_hook = struct.unpack_from("<I", stock_fw, hook_off)[0]
    if orig_hook != 0xE35C0000:
        raise ValueError(f"Unexpected instruction at 0x{dev['hook_addr']:08x}: 0x{orig_hook:08x}")
    tail_off = dev["stub_patch_addr"] - SRAM_BASE
    if any(stock_fw[tail_off:0x1000]):
        raise ValueError(
            f"Expected all-zero free tail at 0x{tail_off:03x}..0x0FFF in stock Stage-1 stub")

    # Assemble Stage-1 dual-boot stub
    stub_code = build_stage1_dualboot_stub(
        trigger_key=trigger_key,
        slot2_hdr_lba=SLOT2_HDR_LBA,
        delay_iters=delay_iters,
        default_slot=default_slot,
        device=device,
    )

    # Prepare Slot-2 payload
    if slot2_bin_path is not None:
        slot2_payload = slot2_bin_path.read_bytes()
        slot2_desc = str(slot2_bin_path)
    elif dev["clone_patch"]:
        slot2_payload = make_cloned_v151_slot2(stock_fw, version_tag=clone_version, banner_tag=clone_banner)
        slot2_desc = f"cloned-v1.51(Ver {clone_version}0, {clone_banner})"
    else:
        # LS-100: plain clone of stock main image (version-string offsets
        # not yet pinned, so no clone tagging patch).
        slot2_payload = stock_fw[0x1000:]
        slot2_desc = f"cloned-{dev['stock_label']}"

    dm5b_hdr = build_dm5b_header(slot2_payload, load_addr=load_addr,
                                 entry_addr=entry_addr, magic=dev["magic"])

    total_size = SLOT2_OFFSET + len(dm5b_hdr) + len(slot2_payload)
    if total_size > dev["part1_max_bytes"]:
        raise ValueError(
            f"Combined dual-boot image ({total_size} bytes) exceeds eMMC Partition 1 limit "
            f"({dev['part1_max_bytes']} bytes)"
        )

    # Build combined output image
    out = bytearray(total_size)
    out[0 : len(stock_fw)] = stock_fw
    # Patch hook instruction: b stub_patch_addr
    branch_delta = (dev["stub_patch_addr"] - (dev["hook_addr"] + 8)) >> 2
    branch_insn = 0xEA000000 | (branch_delta & 0xFFFFFF)
    struct.pack_into("<I", out, hook_off, branch_insn)
    # Write dual-boot selector code into 0x0DAC..0x0FFF
    out[tail_off : tail_off + len(stub_code)] = stub_code
    # Write Slot-2 DM5B header & payload at 16 MiB offset
    out[SLOT2_OFFSET : SLOT2_OFFSET + len(dm5b_hdr)] = dm5b_hdr
    out[SLOT2_OFFSET + len(dm5b_hdr) : total_size] = slot2_payload

    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_bytes(out)

    return {
        "output": str(output_path),
        "total_bytes": total_size,
        "total_sectors": (total_size + SECTOR_SIZE - 1) // SECTOR_SIZE,
        "device": device.lower(),
        "part1_max_bytes": dev["part1_max_bytes"],
        "sha256": hashlib.sha256(out).hexdigest(),
        "default_slot": default_slot,
        "trigger_key": trigger_key.upper(),
        "trigger_pins": dev["key_matrix"][trigger_key.upper()],
        "stage1_patch_bytes": len(stub_code),
        "stage1_free_remaining": (dev["stub_end_addr"] - dev["stub_patch_addr"]) - len(stub_code),
        "slot1_bytes": len(stock_fw) - 0x1000,
        "slot2_offset": SLOT2_OFFSET,
        "slot2_hdr_lba": SLOT2_HDR_LBA,
        "slot2_payload_lba": SLOT2_PAYLOAD_LBA,
        "slot2_source": slot2_desc,
        "slot2_bytes": len(slot2_payload),
        "slot2_load_addr": f"0x{load_addr:08x}",
        "slot2_entry_addr": f"0x{entry_addr:08x}",
        "slot2_checksum": f"0x{word_checksum32(slot2_payload):08x}",
    }


def main(argv: Optional[List[str]] = None) -> int:
    repo = Path(__file__).resolve().parents[2]
    default_fw = repo / "build/v151/st1/res251.bin"
    default_out = repo / "build/t2020_firm_dualboot.bin"

    ap = argparse.ArgumentParser(description="Build dual-boot Olympus DM-5 / LS-100 firmware image")
    ap.add_argument("--device", default="dm5", choices=sorted(DEVICES), help="Target device (default: dm5)")
    ap.add_argument("--stock-fw", type=Path, default=None,
                    help="Path to unmodified stock firmware (default: build/v151/st1/res251.bin for dm5, "
                         "build/ls100/st1/t4018_firm.bin for ls100)")
    ap.add_argument("--slot2-bin", type=Path, default=None, help="Custom Slot-2 raw SDRAM binary (default: cloned v1.51)")
    ap.add_argument("--clone-version", default="1.52", help="4-char version string for cloned Slot-2 OS (default: 1.52)")
    ap.add_argument("--clone-banner", default="110920-02", help="9-char UART0 build string for cloned Slot-2 OS")
    ap.add_argument("--trigger-key", default="F1", help="Key held at power-on to boot alternate slot")
    ap.add_argument("--default-slot", type=int, default=1, choices=(1, 2), help="Slot booted on normal power-on (1=stock, 2=custom)")
    ap.add_argument("--load-addr", type=lambda s: int(s, 0), default=DEFAULT_LOAD_ADDR, help="Slot-2 SDRAM load address")
    ap.add_argument("--entry-addr", type=lambda s: int(s, 0), default=None, help="Slot-2 entry address (default: device entry address)")
    ap.add_argument("-o", "--output", type=Path, default=None, help="Output dual-boot firmware .bin path")
    ap.add_argument("--json", action="store_true", help="Print metadata as JSON")
    args = ap.parse_args(argv)

    stock_fw = args.stock_fw or (
        repo / "build/ls100/st1/t4018_firm.bin" if args.device == "ls100" else default_fw)
    output = args.output or (
        repo / "build/t4018_firm_dualboot.bin" if args.device == "ls100" else default_out)
    info = build_dualboot_firmware(
        stock_fw_path=stock_fw,
        output_path=output,
        device=args.device,
        slot2_bin_path=args.slot2_bin,
        trigger_key=args.trigger_key,
        clone_version=args.clone_version,
        clone_banner=args.clone_banner,
        load_addr=args.load_addr,
        entry_addr=args.entry_addr,
        default_slot=args.default_slot,
    )
    if args.json:
        print(json.dumps(info, indent=2))
    else:
        print(
            f"Built {info['output']} ({info['total_bytes']:,} B, {info['total_sectors']} sectors): "
            f"trigger={info['trigger_key']} (GIO {info['trigger_pins'][0]}/{info['trigger_pins'][1]}), "
            f"stub={info['stage1_patch_bytes']} B ({info['stage1_free_remaining']} B spare), "
            f"slot2={info['slot2_source']}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
