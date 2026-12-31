#!/usr/bin/env python3
"""
Build the Olympus DM-5 (v1.51) Folder Mode C overlay and package it into a
fail-safe Dual-Boot firmware image (`build/t2020_firm_folder_mode.bin`).

Slot 2 (default boot):      Stock v1.51 SDRAM image + heap carve-out (0x33600000) +
                            register-safe binary hooks + ARM boot relocator +
                            Clang/LLD-compiled C overlay linked at 0x33600000.
Slot 1 (F1 at power-on):    100% unmodified stock DM-5 v1.51 (also automatic fallback
                            if Slot 2 ever fails header/checksum verification).
"""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import shutil
import struct
import subprocess
import sys
from pathlib import Path
from typing import Dict, List, Tuple

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "emulator" / "tools"))

import build_dualboot_image as db  # noqa: E402
import extract_firmware as fw_ext  # noqa: E402

SDRAM_BASE = 0x30000000
OVERLAY_BASE = 0x33600000
OVERLAY_MAX_BYTES = 2 * 1024 * 1024  # 2 MiB (0x33600000..0x337FFFFF)
HEAP_TOP_PATCH_VA = 0x30000284
ORIG_HEAP_TOP = 0x33800000


def parse_elf_symbols(elf_path: Path) -> Dict[str, int]:
    """Read 32-bit little-endian ELF symbol table without external dependencies."""
    data = elf_path.read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise ValueError(f"Expected 32-bit little-endian ELF: {elf_path}")

    e_shoff = struct.unpack_from("<I", data, 32)[0]
    e_shentsize, e_shnum = struct.unpack_from("<HH", data, 46)

    shdrs = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link, sh_info, sh_addralign, sh_entsize = (
            struct.unpack_from("<10I", data, off)
        )
        shdrs.append((sh_type, sh_offset, sh_size, sh_link, sh_entsize))

    syms: Dict[str, int] = {}
    for sh_type, sh_offset, sh_size, sh_link, sh_entsize in shdrs:
        if sh_type != 2:  # SHT_SYMTAB
            continue
        _, str_off, str_sz, _, _ = shdrs[sh_link]
        strtab = data[str_off : str_off + str_sz]
        count = sh_size // sh_entsize
        for i in range(count):
            st_name, st_value, st_size, st_info, st_other, st_shndx = struct.unpack_from(
                "<IIIBBH", data, sh_offset + i * sh_entsize
            )
            if st_name == 0:
                continue
            end = strtab.find(b"\x00", st_name)
            name = strtab[st_name:end].decode("ascii", errors="replace")
            if name and not name.startswith("$"):
                syms[name] = st_value
    return syms


def encode_thumb_to_arm_jump(patch_va: int, target_va: int) -> bytes:
    """
    Emit a register-safe Thumb-1 -> arbitrary 32-bit address jump trampoline.
    Clobbers ZERO registers (r0-r12, lr, flags untouched).
      - If patch_va % 4 == 0 (12 bytes):
          +0: bx pc            (0x4778) -> ARM at (patch_va + 4)
          +2: nop              (0x46C0)
          +4: ldr pc, [pc, #-4](0xE51FF004) -> loads [patch_va + 8]
          +8: .word target_va
      - If patch_va % 4 == 2 (10 bytes):
          +0: bx pc            (0x4778) -> ARM at Align(patch_va + 4, 4) = patch_va + 2
          +2: ldr pc, [pc, #-4](0xE51FF004) -> loads [patch_va + 6]
          +6: .word target_va
    """
    if patch_va % 4 == 0:
        return struct.pack("<HHI I", 0x4778, 0x46C0, 0xE51FF004, target_va)
    elif patch_va % 4 == 2:
        return struct.pack("<H I I", 0x4778, 0xE51FF004, target_va)
    else:
        raise ValueError(f"Unaligned Thumb patch VA: 0x{patch_va:08x}")


def assemble_boot_relocator(
    reloc_va: int,
    src_va: int,
    dst_va: int,
    copy_bytes: int,
    bss_start_va: int,
    bss_end_va: int,
    stock_entry_va: int = SDRAM_BASE,
) -> bytes:
    """
    Assemble a tiny ARMv6 relocator executed directly by Stage-1 dual-boot
    (`blx entry_addr` with MMU & caches still OFF):
      1. Copy [src_va .. src_va + copy_bytes) -> [dst_va .. dst_va + copy_bytes)
      2. Zero [bss_start_va .. bss_end_va)
      3. Jump to stock SDRAM reset vector (0x30000000).
    """
    assert reloc_va % 4 == 0
    assert src_va % 4 == 0 and dst_va % 4 == 0
    copy_aligned = (copy_bytes + 3) & ~3

    a = db.ArmAssembler(reloc_va)
    a.ldr_lit(0, src_va)
    a.ldr_lit(1, dst_va)
    a.ldr_lit(2, dst_va + copy_aligned)
    a.label("copy_loop")
    a.cmp_reg(1, 2)
    a.b_label("copy_done", cond=db.ArmAssembler.EQ)
    a.ldr_post_inc(3, 0, 4)
    a.str_imm(3, 1, 0)
    a.add_imm(1, 1, 4)
    a.b_label("copy_loop")

    a.label("copy_done")
    a.ldr_lit(1, bss_start_va)
    a.ldr_lit(2, bss_end_va)
    a.mov_imm(3, 0)
    a.label("bss_loop")
    a.cmp_reg(1, 2)
    a.b_label("bss_done", cond=db.ArmAssembler.EQ)
    a.str_imm(3, 1, 0)
    a.add_imm(1, 1, 4)
    a.b_label("bss_loop")

    a.label("bss_done")
    a.mov_imm(0, 0)
    a.ldr_lit(4, stock_entry_va)
    a.blx_reg(4)
    return a.assemble()


def compile_overlay(mod_dir: Path, build_dir: Path) -> Tuple[Path, Path, Dict[str, int]]:
    """Compile firmware_mod/src/* + vendored Rockbox lib/rbcodec with Clang + LLD."""
    clang = shutil.which("clang")
    lld = shutil.which("ld.lld")
    objcopy = shutil.which("llvm-objcopy")
    if not (clang and lld and objcopy):
        raise RuntimeError(f"Missing LLVM tools on PATH: clang={clang}, ld.lld={lld}, llvm-objcopy={objcopy}")

    obj_dir = build_dir / "obj"
    obj_dir.mkdir(parents=True, exist_ok=True)
    inc_dir = mod_dir / "include"
    src_dir = mod_dir / "src"
    ld_script = mod_dir / "linker" / "symbols.ld"

    rb_root = mod_dir / "third_party" / "rockbox"
    rb_compat = inc_dir / "rb_compat"
    rb_lib = rb_root / "lib" / "rbcodec"
    rb_codecs = rb_lib / "codecs"
    rb_inc_flags = [
        f"-I{rb_compat}",
        f"-I{rb_lib}",
        f"-I{rb_codecs}",
        f"-I{rb_codecs / 'lib'}",
        f"-I{rb_lib / 'dsp'}",
        f"-I{rb_lib / 'metadata'}",
        f"-I{rb_root / 'lib' / 'fixedpoint'}",
        f"-I{rb_root / 'firmware' / 'export'}",
        f"-I{rb_root / 'firmware' / 'include'}",
    ]

    common_flags = [
        "--target=armv6k-none-eabi",
        "-mcpu=arm1176jzf-s",
        "-marm",
        "-mfloat-abi=soft",
        "-ffreestanding",
        "-fno-builtin",
        "-fno-exceptions",
        "-fno-unwind-tables",
        "-ffunction-sections",
        "-fdata-sections",
        "-Os",
        f"-I{inc_dir}",
    ]

    rb_warn_flags = [
        "-Wno-everything",
        "-fno-strict-aliasing",
        "-fcommon",
    ]

    objs: List[Path] = []
    jobs: List[Tuple[List[str], Path]] = []

    def queue_compile(cmd: List[str], obj: Path) -> None:
        jobs.append((cmd, obj))
        objs.append(obj)

    # 1. Compile our own overlay sources (strict -Wall -Wextra -Werror)
    for src in sorted(list(src_dir.glob("*.c")) + list(src_dir.glob("*.S"))):
        obj = obj_dir / (src.stem + ".o")
        cmd = [clang, *common_flags]
        if src.name == "rb_codec_shim.c":
            cmd += rb_inc_flags
        if src.suffix == ".c":
            cmd += ["-Wall", "-Wextra", "-Werror"]
            if src.name == "rb_codec_shim.c":
                cmd += ["-Wno-unused-parameter"]
        cmd += ["-c", str(src), "-o", str(obj)]
        queue_compile(cmd, obj)

    # 2. Compile vendored Rockbox codec libraries
    rb_obj_dir = obj_dir / "rb"
    rb_obj_dir.mkdir(parents=True, exist_ok=True)

    def compile_rb_file(src: Path, tag: str, extra_flags: List[str] | None = None, prepend_inc: List[str] | None = None) -> None:
        safe = tag.replace("/", "_").replace("\\", "_")
        obj = rb_obj_dir / (safe + ".o")
        cmd = [clang, *common_flags]
        if prepend_inc:
            cmd += prepend_inc
        cmd += [*rb_inc_flags, *rb_warn_flags]
        if src.suffix == ".c":
            cmd += ["-include", str(rb_compat / "rbcodecconfig.h")]
        if extra_flags:
            cmd += extra_flags
        cmd += ["-c", str(src), "-o", str(obj)]
        queue_compile(cmd, obj)

    # Shared fixedpoint + codec support libs
    shared_rb_files = [
        (rb_root / "lib/fixedpoint/fixedpoint.c", "fp_fixedpoint", []),
        (rb_codecs / "lib/ffmpeg_bitstream.c", "lib_bitstream", []),
        (rb_codecs / "lib/fft-ffmpeg.c", "lib_fft", []),
        (rb_codecs / "lib/mdct.c", "lib_mdct", []),
        (rb_codecs / "lib/mdct_lookup.c", "lib_mdct_lookup", []),
    ]
    for path, tag, ef in shared_rb_files:
        if path.exists():
            compile_rb_file(path, tag, ef)

    # Codec sub-libraries
    lib_groups = [
        ("libpcm", rb_codecs / "libpcm", []),
        ("libffmpegFLAC", rb_codecs / "libffmpegFLAC", []),
        ("libtremor", rb_codecs / "libtremor", [f"-I{rb_codecs / 'libtremor'}"]),
        ("libm4a", rb_codecs / "libm4a", [f"-I{rb_codecs / 'libm4a'}"]),
        ("libfaad", rb_codecs / "libfaad", [f"-I{rb_codecs / 'libfaad'}"]),
        ("libalac", rb_codecs / "libalac", [f"-I{rb_codecs / 'libalac'}"]),
        ("libmad", rb_codecs / "libmad", [f"-I{rb_codecs / 'libmad'}"]),
        ("libwavpack", rb_codecs / "libwavpack", [f"-I{rb_codecs / 'libwavpack'}", "-include", "codeclib.h"]),
    ]
    for name, ldir, eflags in lib_groups:
        for src in sorted(list(ldir.rglob("*.c")) + list(ldir.rglob("*.S"))):
            rel = src.relative_to(ldir).as_posix()
            # Only pass -include *.h flags to C files, not .S assembly files
            f_flags = eflags
            if src.suffix == ".S" and "-include" in eflags:
                f_flags = []
                skip = False
                for x in eflags:
                    if skip:
                        skip = False
                        continue
                    if x == "-include":
                        skip = True
                        continue
                    f_flags.append(x)
            compile_rb_file(src, f"{name}_{rel}", f_flags)

    # libopus (prepend opus_dir so libopus/config.h wins over rb_compat/config.h,
    # and prefix ogg_* so libopus/ogg/framing.c never clashes with libtremor)
    opus_dir = rb_codecs / "libopus"
    opus_inc = [
        f"-I{opus_dir}",
        f"-I{opus_dir / 'celt'}",
        f"-I{opus_dir / 'silk'}",
        f"-I{opus_dir / 'silk' / 'fixed'}",
    ]
    opus_c_flags = [
        "-DHAVE_CONFIG_H",
        "-include", str(rb_compat / "opus_ogg_prefix.h"),
    ]
    opus_s_flags = [
        "-DHAVE_CONFIG_H",
    ]
    for src in sorted(list(opus_dir.rglob("*.c")) + list(opus_dir.rglob("*.S"))):
        rel = src.relative_to(opus_dir).as_posix()
        compile_rb_file(
            src,
            f"libopus_{rel}",
            opus_s_flags if src.suffix == ".S" else opus_c_flags,
            prepend_inc=opus_inc,
        )

    # 3. Compile the 10 top-level Rockbox codec entrypoints with unique symbol names
    codec_entries = [
        ("wav", "wav.c", [], []),
        ("aiff", "aiff.c", [], []),
        ("flac", "flac.c", [], []),
        ("vorbis", "vorbis.c", [f"-I{rb_codecs / 'libtremor'}"], []),
        ("opus", "opus.c", ["-include", str(rb_compat / "opus_ogg_prefix.h")], []),
        ("aac", "aac.c", [f"-I{rb_codecs / 'libfaad'}", f"-I{rb_codecs / 'libm4a'}"], []),
        ("aac_bsf", "aac_bsf.c", [f"-I{rb_codecs / 'libfaad'}"], []),
        ("alac", "alac.c", [f"-I{rb_codecs / 'libalac'}", f"-I{rb_codecs / 'libm4a'}"], []),
        ("wavpack", "wavpack.c", [f"-I{rb_codecs / 'libwavpack'}"], []),
        ("mpa", "mpa.c", [f"-I{rb_codecs / 'libmad'}"], []),
    ]
    for cname, fname, eflags, pinc in codec_entries:
        compile_rb_file(
            rb_codecs / fname,
            f"codec_{cname}",
            [
                *eflags,
                f"-Dcodec_main=rb_{cname}_codec_main",
                f"-Dcodec_run=rb_{cname}_codec_run",
            ],
            prepend_inc=pinc,
        )

    def run_job(job: Tuple[List[str], Path]) -> Tuple[Path, int, str]:
        cmd, obj = job
        res = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        return obj, res.returncode, res.stdout

    failures: List[Tuple[Path, str]] = []
    with ThreadPoolExecutor() as pool:
        for obj, rc, out in pool.map(run_job, jobs):
            if rc != 0:
                failures.append((obj, out))
    if failures:
        for obj, out in failures[:12]:
            sys.stderr.write(f"=== FAILED: {obj.name} ===\n{out}\n")
        raise RuntimeError(f"{len(failures)} object(s) failed to compile")

    elf_path = build_dir / "folder_mode.elf"
    map_path = build_dir / "folder_mode.map"
    hook_exports = [
        "hook_shell_init",
        "hook_home_get_count",
        "hook_home_get_guide_id",
        "hook_home_redraw",
        "hook_home_on_enter",
        "hook_home_on_exit",
        "hook_home_on_event",
        "hook_home_on_stage_msg",
        "hook_pic_on_enter",
        "hook_pic_on_exit",
        "hook_pic_on_event",
        "hook_pic_on_stage_msg",
        "hook_key_poll_get_stage",
        "hook_pref_datetime_on_event",
        "hook_pref_play_on_enter",
        "hook_pref_play_on_exit",
        "hook_pref_play_on_event",
        "hook_pref_play_on_stage_msg",
        "hook_pref_play_redraw",
        "hook_pref_play_get_guide_id",
        "hook_audenc_fopen",
        "hook_tts_prepare",
        "hook_tts_vocalizer_cb",
        "hook_tts_wait_eos",
        "hook_tts_teardown",
        "hook_tts_stop_audctrl",
    ]
    link_cmd = [
        lld,
        "-T", str(ld_script),
        "-e", "hook_shell_init",
        "--gc-sections",
        *[arg for sym in hook_exports for arg in ("-u", sym)],
        f"-Map={map_path}",
        *[str(o) for o in objs],
        "-o", str(elf_path),
    ]
    subprocess.run(link_cmd, check=True)

    bin_path = build_dir / "folder_mode.bin"
    subprocess.run([objcopy, "-O", "binary", str(elf_path), str(bin_path)], check=True)

    syms = parse_elf_symbols(elf_path)
    total_size = syms["__overlay_end"] - syms["__overlay_start"]
    if total_size > OVERLAY_MAX_BYTES:
        raise RuntimeError(f"Overlay size {total_size} exceeds 2 MiB budget ({OVERLAY_MAX_BYTES})")
    return elf_path, bin_path, syms


def apply_patch_checked(buf: bytearray, va: int, expected: bytes, replacement: bytes, desc: str) -> None:
    off = va - SDRAM_BASE
    actual = bytes(buf[off : off + len(expected)])
    if actual != expected:
        raise ValueError(
            f"Patch verification failed for {desc} @ 0x{va:08x}: "
            f"expected {expected.hex()}, got {actual.hex()}"
        )
    buf[off : off + len(replacement)] = replacement


def build_mod_firmware(
    stock_fw_path: Path,
    output_path: Path,
    build_dir: Path,
    trigger_key: str = "F1",
    default_slot: int = 2,
) -> dict:
    mod_dir = REPO_ROOT / "firmware_mod"
    elf_path, bin_path, syms = compile_overlay(mod_dir, build_dir)
    overlay_bin = bin_path.read_bytes()

    stock_fw = stock_fw_path.read_bytes()
    # Clone stock v1.51 SDRAM image with custom Slot-2 version & UART0 banner
    sdram = bytearray(db.make_cloned_v151_slot2(stock_fw, version_tag="1.52", banner_tag="110920-FM"))

    # 1. Carve out 2 MiB from cached OS heap: 0x33800000 -> 0x33600000
    apply_patch_checked(
        sdram,
        HEAP_TOP_PATCH_VA,
        struct.pack("<I", ORIG_HEAP_TOP),
        struct.pack("<I", OVERLAY_BASE),
        "cached heap upper bound",
    )

    # 2. Hook FUN_30008688 (boot UART0 shell init) -> hook_shell_init
    # Verified stock bytes at 0x30008688 (Thumb-1, 4-byte aligned, 32 B function)
    shell_init_va = 0x30008688
    expected_shell_init = bytes.fromhex("10b5c5480088002809d1c448")
    apply_patch_checked(
        sdram,
        shell_init_va,
        expected_shell_init,
        encode_thumb_to_arm_jump(shell_init_va, syms["hook_shell_init"]),
        "FUN_30008688 -> hook_shell_init",
    )

    # 3. Hook Home.c leaf helpers (count, guide ID, viewport-clamped redraw)
    apply_patch_checked(
        sdram,
        0x301b7bc8,
        bytes.fromhex("10b5a0f77bfe0446a0f720fe"),
        encode_thumb_to_arm_jump(0x301b7bc8, syms["hook_home_get_count"]),
        "FUN_301b7bc8 -> hook_home_get_count",
    )
    apply_patch_checked(
        sdram,
        0x301b7b22,
        bytes.fromhex("f8b500240546a0f7ccfe"),
        encode_thumb_to_arm_jump(0x301b7b22, syms["hook_home_get_guide_id"]),
        "FUN_301b7b22 -> hook_home_get_guide_id",
    )
    apply_patch_checked(
        sdram,
        0x301b7cb8,
        bytes.fromhex("feb5524c20465ff0a9f80190"),
        encode_thumb_to_arm_jump(0x301b7cb8, syms["hook_home_redraw"]),
        "FUN_301b7cb8 -> hook_home_redraw",
    )

    # 4. Patch Home (0x30c8e8b4) and Stage 0x0E PictureBrowser (0x30c9cef8) callback tables
    apply_patch_checked(
        sdram,
        0x30c8e8b4,
        struct.pack("<7I", 0x301b7e5f, 0x301b7ead, 0x301b88b5, 0, 0, 0, 0x301b88ef),
        struct.pack(
            "<7I",
            syms["hook_home_on_enter"],
            syms["hook_home_on_exit"],
            syms["hook_home_on_event"],
            0, 0, 0,
            syms["hook_home_on_stage_msg"],
        ),
        "Home GealStageCallbacks @ 0x30c8e8b4",
    )
    apply_patch_checked(
        sdram,
        0x30c9cef8,
        struct.pack("<7I", 0x301ac5bf, 0x301ac645, 0x301acc13, 0, 0, 0, 0x301acc4b),
        struct.pack(
            "<7I",
            syms["hook_pic_on_enter"],
            syms["hook_pic_on_exit"],
            syms["hook_pic_on_event"],
            0, 0, 0,
            syms["hook_pic_on_stage_msg"],
        ),
        "Stage 0x0E GealStageCallbacks @ 0x30c9cef8",
    )

    # 4b. Patch Stage 0x73 PrefDateTime.c on_event callback (instant component-only TTS)
    apply_patch_checked(
        sdram,
        0x30c96940,
        struct.pack("<7I", 0x301a3351, 0x301a3405, 0x301a38c1, 0, 0, 0, 0x301a38f9),
        struct.pack(
            "<7I",
            0x301a3351,
            0x301a3405,
            syms["hook_pref_datetime_on_event"],
            0, 0, 0,
            0x301a38f9,
        ),
        "Stage 0x73 PrefDateTime GealStageCallbacks @ 0x30c96940",
    )

    # 4c. Patch PrefPlay.c (Settings -> Playback Menu) to add item 8: MP3 Decoder (DSP / Rockbox)
    apply_patch_checked(
        sdram,
        0x30c94120,
        struct.pack("<7I", 0x301a22eb, 0x301a237d, 0x301a26db, 0, 0, 0, 0x301a2715),
        struct.pack(
            "<7I",
            syms["hook_pref_play_on_enter"],
            syms["hook_pref_play_on_exit"],
            syms["hook_pref_play_on_event"],
            0, 0, 0,
            syms["hook_pref_play_on_stage_msg"],
        ),
        "PrefPlay GealStageCallbacks @ 0x30c94120",
    )
    apply_patch_checked(
        sdram,
        0x301a21c4,
        bytes.fromhex("feb5aa4c204674f023fe0190"),
        encode_thumb_to_arm_jump(0x301a21c4, syms["hook_pref_play_redraw"]),
        "FUN_301a21c4 -> hook_pref_play_redraw",
    )
    apply_patch_checked(
        sdram,
        0x301a212e,
        bytes.fromhex("10b50024034694f7f2e9"),
        encode_thumb_to_arm_jump(0x301a212e, syms["hook_pref_play_get_guide_id"]),
        "FUN_301a212e -> hook_pref_play_get_guide_id",
    )

    # 5. Hook FUN_3016f742 (AudEnc output fopen) -> hook_audenc_fopen (Unicode folder lossless recording)
    apply_patch_checked(
        sdram,
        0x3016f742,
        bytes.fromhex("10b5ffb0ffb0ffb08bb0"),
        encode_thumb_to_arm_jump(0x3016f742, syms["hook_audenc_fopen"]),
        "FUN_3016f742 -> hook_audenc_fopen",
    )

    # 5b. Hook FUN_301a9ea2 @ 0x301a9eb2 (KEYCNT stage-ID check) -> hook_key_poll_get_stage
    # Returns stock Stage 0x0A (10) during Folder Mode playback so LEFT/RIGHT taps defer to key-up
    # and holds >= ~500 ms emit 0x11/0x12 repeat/release events instead of immediately skipping tracks.
    apply_patch_checked(
        sdram,
        0x301a9eb2,
        bytes.fromhex("284660400746274072f045ff"),
        encode_thumb_to_arm_jump(0x301a9eb2, syms["hook_key_poll_get_stage"]) + bytes.fromhex("c046"),
        "FUN_301a9ea2 @ 0x301a9eb2 -> hook_key_poll_get_stage",
    )

    # 6. Fix stock Olympus v1.51 bug in TTS broker task (FUN_30159dc6 @ 0x30159f6a..0x30159f7a):
    # When draining queued TTS requests, stock code checked OLD opcode [sp,#0x218] (9986) instead of
    # NEW opcode [sp,#0x214] (9985) for opcodes 2/8/9, causing stale/freed UTF-16 pointers whenever a
    # TTS_SpeakUTF16 (opcode 2) immediately followed a TTS_SpeakGuideID (opcode 1) in the 150ms window.
    apply_patch_checked(
        sdram,
        0x30159f6a,
        bytes.fromhex("8699022905d08699082902d08699092906d1"),
        bytes.fromhex("8599022905d08599082902d08599092906d1"),
        "FUN_30159dc6 TTS drain opcode bugfix (sp+#0x218 -> sp+#0x214)",
    )

    # 7. Low-latency streaming TTS pipeline (replaces OpenMAX full-utterance buffering & long sleeps):
    #    - 0x3015a014..0x3015a019: NOP out broker debounce `movs r0,#0x96; blx tk_dly_tsk` (150ms -> 0ms)
    #    - FUN_3015b870 -> hook_tts_prepare (direct AUDDEV @ 100% speed + warm handle reuse)
    #    - FUN_3015a34e -> hook_tts_vocalizer_cb (leading-silence trim + 20ms/37.5ms streaming + instant abort)
    #    - FUN_3015b6fc -> hook_tts_wait_eos (20 ms cancel poll instead of 600 ms)
    #    - FUN_3015b69a -> hook_tts_teardown (1.5 s warm DAC + AUDDEV handle idle hold)
    #    - FUN_3015a23a -> hook_tts_stop_audctrl (fast full teardown without hardcoded 50 ms sleep)
    apply_patch_checked(
        sdram,
        0x3015a014,
        bytes.fromhex("9620d4f72eee"),
        bytes.fromhex("c046c046c046"),
        "FUN_30159dc6 TTS debounce delay 150ms -> 0ms (NOP)",
    )
    apply_patch_checked(
        sdram,
        0x3015b870,
        bytes.fromhex("70b5054600242846fef7dffc"),
        encode_thumb_to_arm_jump(0x3015b870, syms["hook_tts_prepare"]),
        "FUN_3015b870 -> hook_tts_prepare",
    )
    apply_patch_checked(
        sdram,
        0x3015a34e,
        bytes.fromhex("ffb583b00c9e059d0698"),
        encode_thumb_to_arm_jump(0x3015a34e, syms["hook_tts_vocalizer_cb"]),
        "FUN_3015a34e -> hook_tts_vocalizer_cb",
    )
    apply_patch_checked(
        sdram,
        0x3015b6fc,
        bytes.fromhex("f8b504460020009000250026"),
        encode_thumb_to_arm_jump(0x3015b6fc, syms["hook_tts_wait_eos"]),
        "FUN_3015b6fc -> hook_tts_wait_eos",
    )
    apply_patch_checked(
        sdram,
        0x3015b69a,
        bytes.fromhex("30b591b0044600252046"),
        encode_thumb_to_arm_jump(0x3015b69a, syms["hook_tts_teardown"]),
        "FUN_3015b69a -> hook_tts_teardown",
    )
    apply_patch_checked(
        sdram,
        0x3015a23a,
        bytes.fromhex("f8b5044600260025606b"),
        encode_thumb_to_arm_jump(0x3015a23a, syms["hook_tts_stop_audctrl"]),
        "FUN_3015a23a -> hook_tts_stop_audctrl",
    )

    # 3. Append ARM boot relocator + overlay binary after stock SDRAM image
    while len(sdram) % 4 != 0:
        sdram.append(0)
    reloc_va = SDRAM_BASE + len(sdram)
    reloc_slot_bytes = 0x80  # 128 B reserved for relocator code + literals
    overlay_src_va = reloc_va + reloc_slot_bytes

    reloc_code = assemble_boot_relocator(
        reloc_va=reloc_va,
        src_va=overlay_src_va,
        dst_va=OVERLAY_BASE,
        copy_bytes=len(overlay_bin),
        bss_start_va=syms["__overlay_bss_start"],
        bss_end_va=syms["__overlay_bss_end"],
        stock_entry_va=SDRAM_BASE,
    )
    if len(reloc_code) > reloc_slot_bytes:
        raise RuntimeError(f"Boot relocator too large: {len(reloc_code)} > {reloc_slot_bytes}")

    sdram.extend(reloc_code)
    sdram.extend(b"\x00" * (reloc_slot_bytes - len(reloc_code)))
    sdram.extend(overlay_bin)

    slot2_path = build_dir / "slot2_folder_mode.bin"
    slot2_path.write_bytes(sdram)

    db_info = db.build_dualboot_firmware(
        stock_fw_path=stock_fw_path,
        output_path=output_path,
        slot2_bin_path=slot2_path,
        trigger_key=trigger_key,
        load_addr=SDRAM_BASE,
        entry_addr=reloc_va,
        default_slot=default_slot,
    )
    db_info.update(
        {
            "overlay_elf": str(elf_path),
            "overlay_load_bytes": len(overlay_bin),
            "overlay_bss_bytes": syms["__overlay_bss_end"] - syms["__overlay_bss_start"],
            "overlay_total_bytes": syms["__overlay_end"] - syms["__overlay_start"],
            "relocator_va": f"0x{reloc_va:08x}",
            "hook_shell_init": f"0x{syms['hook_shell_init']:08x}",
        }
    )
    return db_info


def main() -> int:
    default_fw = fw_ext.DEFAULT_FW_V151
    default_out = REPO_ROOT / "build/t2020_firm_folder_mode.bin"
    default_build = REPO_ROOT / "build/folder_mode"

    ap = argparse.ArgumentParser(description="Build Olympus DM-5 Folder Mode dual-boot firmware")
    ap.add_argument("--stock-fw", type=Path, default=default_fw, help="Path to extracted stock v1.51 res251.bin")
    ap.add_argument(
        "--installer",
        type=Path,
        default=None,
        help="Optional DM4_5_FWUPDATE_V151.exe (extracts & SHA-256 verifies res251.bin automatically)",
    )
    ap.add_argument("-o", "--output", type=Path, default=default_out)
    ap.add_argument("--build-dir", type=Path, default=default_build)
    ap.add_argument("--trigger-key", default="F1")
    ap.add_argument("--default-slot", type=int, default=2, choices=(1, 2))
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    stock_fw = args.stock_fw
    if args.installer is not None:
        extracted = fw_ext.extract_installer(args.installer, args.build_dir / "extracted", with_st2=False)
        stock_fw = Path(extracted["fw_path"])

    info = build_mod_firmware(
        stock_fw,
        args.output,
        args.build_dir,
        trigger_key=args.trigger_key,
        default_slot=args.default_slot,
    )
    if args.json:
        print(json.dumps(info, indent=2))
    else:
        print(
            f"Built {info['output']}: overlay={info['overlay_load_bytes']} B load + "
            f"{info['overlay_bss_bytes']} B bss (entry={info['relocator_va']}, "
            f"hook_shell_init={info['hook_shell_init']})"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
