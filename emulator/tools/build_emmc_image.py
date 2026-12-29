#!/usr/bin/env python3
"""
Build a deterministic virtual eMMC raw disk image for the Olympus DM-5 emulator.

Layout:
  - Sector 0: MBR with three FAT32 primary partitions matching real DM-5 eMMC:
      * Partition 1 (A: boot/factory): starts at sector 65536 (32 MiB offset), size 32 MiB
      * Partition 2 (B: system):       starts at sector 131072 (64 MiB offset), size 96 MiB
        Populated with all 284 extracted st2 system files under /system/...
      * Partition 3 (C: user):         starts at sector 327680 (160 MiB offset), size 128 MiB
        Formatted with standard Olympus DM-5 recorder folders (RECORDER/FOLDER_A..E,
        MUSIC, PODCAST, AUDIBLE, DAISY, PICTURE, TEXT, SCHEDULE) + optional user files.
  - Boot firmware area (sectors 1..65535, 32 MiB reserved gap before Partition 1):
      * Sector 1 (byte offset 0x200): unmodified t2020_firm.bin (v1.51 or v1.30)
        so boot_load_sdram_image (0xA0000D08) or QEMU direct loader can read it verbatim.

Pure Python (standard library only), zero external dependencies.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import struct
import sys
from pathlib import Path
from typing import Dict, List, Optional, Tuple

SECTOR_SIZE = 512
BOOT_FW_SECTOR = 1
PART1_MAX_SECTORS = 137086 # Real hardware Partition 1 limit (~66.94 MiB before B: at LBA 137088)
PART1_LBA = 65536          # Default 32 MiB offset (auto-expanded to 68 MiB if fw > 32 MiB)
PART1_SECTORS = 65536      # 32 MiB (A: hidden boot/factory partition)
PART2_LBA = PART1_LBA + PART1_SECTORS  # 64 MiB offset (131072)
PART2_SECTORS = 196608     # 96 MiB (B: hidden system partition; st2 files ~42 MiB)
PART3_LBA = PART2_LBA + PART2_SECTORS  # 160 MiB offset (327680)
PART3_SECTORS = 262144     # 128 MiB (C: internal user storage — RECORDER/FOLDER_A..E)
TOTAL_SECTORS = PART3_LBA + PART3_SECTORS  # 288 MiB total image


def _lfn_checksum(short_name_11: bytes) -> int:
    s = 0
    for b in short_name_11:
        s = (((s & 1) << 7) + (s >> 1) + b) & 0xFF
    return s


def _make_short_name(name: str, existing: set[bytes]) -> bytes:
    """Create a valid 8.3 uppercase FAT short name, disambiguating with ~N if needed."""
    valid = set("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789$%'-_@~`!(){}^#&")
    upper = name.upper()
    if "." in upper:
        stem, ext = upper.rsplit(".", 1)
    else:
        stem, ext = upper, ""
    clean_stem = "".join(c for c in stem if c in valid) or "FILE"
    clean_ext = "".join(c for c in ext if c in valid)[:3]

    needs_tilde = (
        len(clean_stem) > 8
        or len(ext) > 3
        or clean_stem != stem
        or clean_ext != ext
    )

    if not needs_tilde:
        cand = clean_stem.ljust(8).encode("ascii") + clean_ext.ljust(3).encode("ascii")
        if cand not in existing:
            return cand

    for idx in range(1, 999999):
        suffix = f"~{idx}"
        base = clean_stem[: max(1, 8 - len(suffix))] + suffix
        cand = base.ljust(8).encode("ascii") + clean_ext.ljust(3).encode("ascii")
        if cand not in existing:
            return cand
    raise RuntimeError(f"Could not generate 8.3 name for {name}")


def _encode_lfn_entries(name: str, short_name_11: bytes) -> List[bytes]:
    """Encode VFAT Long File Name (LFN) 32-byte directory entries (in reverse order)."""
    checksum = _lfn_checksum(short_name_11)
    # UTF-16LE code units, NUL terminated, padded with 0xFFFF to multiple of 13
    units = [ord(ch) for ch in name]
    if len(units) % 13 != 0:
        units.append(0x0000)
        while len(units) % 13 != 0:
            units.append(0xFFFF)

    num_entries = len(units) // 13
    entries: List[bytes] = []
    for seq in range(num_entries, 0, -1):
        chunk = units[(seq - 1) * 13 : seq * 13]
        order = seq | (0x40 if seq == num_entries else 0)
        part1 = struct.pack("<5H", *chunk[0:5])
        part2 = struct.pack("<6H", *chunk[5:11])
        part3 = struct.pack("<2H", *chunk[11:13])
        entry = (
            struct.pack("<B", order)
            + part1
            + struct.pack("<BBB", 0x0F, 0x00, checksum)
            + part2
            + struct.pack("<H", 0x0000)
            + part3
        )
        assert len(entry) == 32
        entries.append(entry)
    return entries


class Fat32Partition:
    """In-memory FAT32 partition builder (4 KiB clusters, LFN support)."""

    def __init__(self, total_sectors: int, volume_label: str, partition_lba: int):
        self.total_sectors = total_sectors
        self.volume_label = volume_label[:11].ljust(11).encode("ascii")
        self.partition_lba = partition_lba
        self.sectors_per_cluster = 8  # 4096 bytes per cluster
        self.cluster_size = self.sectors_per_cluster * SECTOR_SIZE
        self.reserved_sectors = 32
        self.num_fats = 2

        # Compute FAT size in sectors
        data_sectors_est = total_sectors - self.reserved_sectors
        clusters_est = data_sectors_est // self.sectors_per_cluster
        self.fat_sectors = ((clusters_est + 2) * 4 + SECTOR_SIZE - 1) // SECTOR_SIZE
        self.data_start_sector = self.reserved_sectors + self.num_fats * self.fat_sectors
        self.num_clusters = (total_sectors - self.data_start_sector) // self.sectors_per_cluster

        self.fat: List[int] = [0] * (self.num_clusters + 2)
        self.fat[0] = 0x0FFFFFF8
        self.fat[1] = 0x0FFFFFFF
        self.fat[2] = 0x0FFFFFFF  # root directory cluster
        self.next_free_cluster = 3

        # Map cluster_index -> bytearray (4096 bytes)
        self.clusters: Dict[int, bytearray] = {2: bytearray(self.cluster_size)}

        # Directory tree tracking: tuple(path_parts_lower) -> {cluster, entries_bytes, short_names}
        self.dirs: Dict[Tuple[str, ...], dict] = {
            (): {
                "cluster": 2,
                "entries": bytearray(),
                "short_names": set(),
            }
        }
        # Add volume label entry to root directory
        vol_entry = self.volume_label + struct.pack(
            "<BBBHHHHHHHL", 0x08, 0, 0, 0, 0x3D9B, 0x3D9B, 0, 0, 0x3D9B, 0, 0
        )
        self.dirs[()]["entries"].extend(vol_entry)

    def _alloc_clusters(self, count: int) -> List[int]:
        if count <= 0:
            return []
        if self.next_free_cluster + count > self.num_clusters + 2:
            raise RuntimeError("FAT32 partition out of space")
        allocated = list(range(self.next_free_cluster, self.next_free_cluster + count))
        self.next_free_cluster += count
        for i, c in enumerate(allocated):
            self.fat[c] = allocated[i + 1] if i + 1 < len(allocated) else 0x0FFFFFFF
        return allocated

    def _add_dir_entry(
        self, parent_key: Tuple[str, ...], name: str, attr: int, first_cluster: int, size: int
    ) -> None:
        parent = self.dirs[parent_key]
        short = _make_short_name(name, parent["short_names"])
        parent["short_names"].add(short)

        # Always add LFN entries if case/length doesn't match plain 8.3 uppercase
        need_lfn = (
            name.upper() != name
            or len(name.rsplit(".", 1)[0]) > 8
            or ("." in name and len(name.rsplit(".", 1)[1]) > 3)
            or " " in name
            or name.count(".") > 1
        )
        if need_lfn:
            for lfn in _encode_lfn_entries(name, short):
                parent["entries"].extend(lfn)

        hi = (first_cluster >> 16) & 0xFFFF
        lo = first_cluster & 0xFFFF
        # Fixed deterministic timestamp: 2012-09-01 00:00:00 (v1.51 release month)
        fat_date = ((2012 - 1980) << 9) | (9 << 5) | 1
        fat_time = 0
        entry = short + struct.pack(
            "<BBBHHHHHHHL",
            attr,
            0x00,
            0x00,
            fat_time,
            fat_date,
            fat_date,
            hi,
            fat_time,
            fat_date,
            lo,
            size,
        )
        parent["entries"].extend(entry)

    def mkdir(self, rel_path: str) -> Tuple[str, ...]:
        parts = [p for p in rel_path.replace("\\", "/").split("/") if p]
        cur: Tuple[str, ...] = ()
        for part in parts:
            nxt = cur + (part.lower(),)
            if nxt not in self.dirs:
                parent_cluster = self.dirs[cur]["cluster"]
                clus = self._alloc_clusters(1)[0]
                self.clusters[clus] = bytearray(self.cluster_size)
                self._add_dir_entry(cur, part, 0x10, clus, 0)

                dot_entries = bytearray()
                fat_date = ((2012 - 1980) << 9) | (9 << 5) | 1
                # "." entry
                dot_entries.extend(
                    b".          "
                    + struct.pack(
                        "<BBBHHHHHHHL",
                        0x10, 0, 0, 0, fat_date, fat_date,
                        (clus >> 16) & 0xFFFF, 0, fat_date, clus & 0xFFFF, 0,
                    )
                )
                # ".." entry (0 if parent is root)
                p_clus = 0 if parent_cluster == 2 else parent_cluster
                dot_entries.extend(
                    b"..         "
                    + struct.pack(
                        "<BBBHHHHHHHL",
                        0x10, 0, 0, 0, fat_date, fat_date,
                        (p_clus >> 16) & 0xFFFF, 0, fat_date, p_clus & 0xFFFF, 0,
                    )
                )
                self.dirs[nxt] = {
                    "cluster": clus,
                    "entries": dot_entries,
                    "short_names": {b".          ", b"..         "},
                }
            cur = nxt
        return cur

    def add_file(self, rel_path: str, data: bytes) -> None:
        norm = rel_path.replace("\\", "/").strip("/")
        if "/" in norm:
            dir_part, fname = norm.rsplit("/", 1)
            parent_key = self.mkdir(dir_part)
        else:
            parent_key, fname = (), norm

        if len(data) == 0:
            first_cluster = 0
        else:
            n_clus = (len(data) + self.cluster_size - 1) // self.cluster_size
            clus_list = self._alloc_clusters(n_clus)
            first_cluster = clus_list[0]
            for i, c in enumerate(clus_list):
                chunk = data[i * self.cluster_size : (i + 1) * self.cluster_size]
                buf = bytearray(self.cluster_size)
                buf[: len(chunk)] = chunk
                self.clusters[c] = buf

        self._add_dir_entry(parent_key, fname, 0x20, first_cluster, len(data))

    def _finalize_directories(self) -> None:
        for d in self.dirs.values():
            raw = bytes(d["entries"])
            n_clus = max(1, (len(raw) + self.cluster_size - 1) // self.cluster_size)
            clus_list = [d["cluster"]]
            if n_clus > 1:
                extra = self._alloc_clusters(n_clus - 1)
                self.fat[d["cluster"]] = extra[0]
                clus_list.extend(extra)
            for i, c in enumerate(clus_list):
                chunk = raw[i * self.cluster_size : (i + 1) * self.cluster_size]
                buf = bytearray(self.cluster_size)
                buf[: len(chunk)] = chunk
                self.clusters[c] = buf

    def _build_boot_sector(self) -> bytes:
        bs = bytearray(SECTOR_SIZE)
        bs[0:3] = b"\xEB\x58\x90"
        bs[3:11] = b"MSDOS5.0"
        struct.pack_into(
            "<HBHBHHBHHHII",
            bs,
            11,
            SECTOR_SIZE,
            self.sectors_per_cluster,
            self.reserved_sectors,
            self.num_fats,
            0,  # root entries (0 for FAT32)
            0,  # total sectors 16
            0xF8,  # media
            0,  # fat size 16
            63,  # sectors per track
            255,  # heads
            self.partition_lba,
            self.total_sectors,
        )
        struct.pack_into(
            "<IHHIHH",
            bs,
            36,
            self.fat_sectors,
            0,  # ext flags
            0,  # fs version
            2,  # root cluster
            1,  # fsinfo sector
            6,  # backup boot sector
        )
        bs[64] = 0x80
        bs[66] = 0x29
        struct.pack_into("<I", bs, 67, 0x444D3501)
        bs[71:82] = self.volume_label
        bs[82:90] = b"FAT32   "
        bs[510:512] = b"\x55\xAA"
        return bytes(bs)

    def _build_fsinfo_sector(self) -> bytes:
        fsi = bytearray(SECTOR_SIZE)
        struct.pack_into("<I", fsi, 0, 0x41615252)
        struct.pack_into("<I", fsi, 484, 0x61417272)
        free_clusters = (self.num_clusters + 2) - self.next_free_cluster
        struct.pack_into("<II", fsi, 488, free_clusters, self.next_free_cluster)
        fsi[510:512] = b"\x55\xAA"
        return bytes(fsi)

    def write_to(self, fp, base_offset: int) -> None:
        self._finalize_directories()

        boot = self._build_boot_sector()
        fsinfo = self._build_fsinfo_sector()
        fp.seek(base_offset)
        fp.write(boot)
        fp.write(fsinfo)
        # Backup boot sector at sector 6
        fp.seek(base_offset + 6 * SECTOR_SIZE)
        fp.write(boot)
        fp.write(fsinfo)

        # Write both FAT copies
        fat_bytes = bytearray(self.fat_sectors * SECTOR_SIZE)
        for idx, val in enumerate(self.fat):
            struct.pack_into("<I", fat_bytes, idx * 4, val)
        for fat_idx in range(self.num_fats):
            fp.seek(base_offset + (self.reserved_sectors + fat_idx * self.fat_sectors) * SECTOR_SIZE)
            fp.write(fat_bytes)

        # Write allocated data clusters
        for c, buf in sorted(self.clusters.items()):
            sector = self.data_start_sector + (c - 2) * self.sectors_per_cluster
            fp.seek(base_offset + sector * SECTOR_SIZE)
            fp.write(buf)


def parse_st2_manifest(st2_dir: Path) -> List[Tuple[int, int, str]]:
    """Parse res250.bin (UTF-16LE) mapping resource IDs to relative paths."""
    manifest_path = st2_dir / "res250.bin"
    raw = manifest_path.read_bytes().decode("utf-16le", errors="ignore")
    entries: List[Tuple[int, int, str]] = []
    for line in raw.splitlines():
        line = line.strip().lstrip("\ufeff")
        if not line:
            continue
        parts = line.split(None, 2)
        if len(parts) != 3:
            continue
        res_id = int(parts[0])
        expected_size = int(parts[1])
        rel_path = parts[2].replace("\\", "/")
        entries.append((res_id, expected_size, rel_path))
    return entries


def build_mbr(
    part1_lba: int = PART1_LBA,
    part2_lba: int = PART2_LBA,
    part3_lba: int = PART3_LBA,
) -> bytes:
    mbr = bytearray(SECTOR_SIZE)
    # Partition 1: A: boot/factory partition (FAT32 LBA = type 0x0C)
    struct.pack_into("<BBBBBBBBII", mbr, 446, 0x00, 0xFE, 0xFF, 0xFF, 0x0C, 0xFE, 0xFF, 0xFF, part1_lba, PART1_SECTORS)
    # Partition 2: B: hidden system partition (FAT32 LBA = type 0x0C)
    struct.pack_into("<BBBBBBBBII", mbr, 462, 0x00, 0xFE, 0xFF, 0xFF, 0x0C, 0xFE, 0xFF, 0xFF, part2_lba, PART2_SECTORS)
    # Partition 3: C: internal user storage / USB mass storage (FAT32 LBA = type 0x0C)
    struct.pack_into("<BBBBBBBBII", mbr, 478, 0x00, 0xFE, 0xFF, 0xFF, 0x0C, 0xFE, 0xFF, 0xFF, part3_lba, PART3_SECTORS)
    mbr[510:512] = b"\x55\xAA"
    return bytes(mbr)


REGION_CODES = {
    "jp": (0, 0),  # Japan: Japanese (Kyoko)
    "us": (2, 1),  # Americas / US: English (Jill)
    "eu": (3, 1),  # Europe / UK: English (Serena)
}


def build_factory_def_prm(fw_bytes: bytes, region: str = "us", model: str = "DM-5") -> Optional[bytes]:
    """
    Build B:/system/T2020_def_prm.dat (0xDA8 bytes) from the firmware's own
    OIDO default template with the requested factory model, region & language.
    """
    magic = b"OIDO\xa8\x0d\x0c\x00\x02\x00\x2c\x01"
    idx = fw_bytes.find(magic)
    if idx < 0 or idx + 0xDA8 > len(fw_bytes):
        return None
    buf = bytearray(fw_bytes[idx : idx + 0xDA8])
    reg_code, lang_code = REGION_CODES[region]
    struct.pack_into("<H", buf, 0x0C + 0x18, reg_code)
    # 8-byte space-padded model ID read by FUN_30158840 (template defaults to "DM-4    ")
    model_bytes = model.encode("ascii")[:8].ljust(8, b" ")
    buf[0x0C + 0x28 : 0x0C + 0x30] = model_bytes
    buf[0x87C + 0x2A] = lang_code
    return bytes(buf)


def build_emmc_image(
    firmware_path: Path,
    st2_dir: Optional[Path],
    output_path: Path,
    extra_user_dir: Optional[Path] = None,
    region: str = "us",
    model: str = "DM-5",
) -> dict:
    fw_bytes = firmware_path.read_bytes()
    fw_sha = hashlib.sha256(fw_bytes).hexdigest()
    fw_sectors = (len(fw_bytes) + SECTOR_SIZE - 1) // SECTOR_SIZE
    if fw_sectors > PART1_MAX_SECTORS:
        raise ValueError(
            f"Firmware image ({len(fw_bytes)} B = {fw_sectors} sectors) exceeds real DM-5 "
            f"Partition 1 capacity ({PART1_MAX_SECTORS} sectors)"
        )
    # Default 32 MiB reserved firmware gap; auto-expand to 68 MiB for large dual-boot images
    part1_lba = PART1_LBA if (BOOT_FW_SECTOR + fw_sectors) <= PART1_LBA else 139264
    part2_lba = part1_lba + PART1_SECTORS
    part3_lba = part2_lba + PART2_SECTORS
    total_sectors = part3_lba + PART3_SECTORS

    # Partition 1 (A:) = Hidden boot/factory partition
    part_a = Fat32Partition(PART1_SECTORS, "DM5_BOOT", part1_lba)
    part_a.mkdir("system")

    # Partition 2 (B:) = Hidden System partition (all 284 st2 assets under /system/...)
    part_b = Fat32Partition(PART2_SECTORS, "DM5_SYS", part2_lba)
    part_b.mkdir("system")
    part_b.mkdir("system/update")

    st2_loaded: List[dict] = []
    if st2_dir is not None and (st2_dir / "res250.bin").exists():
        for res_id, expected_size, rel_path in parse_st2_manifest(st2_dir):
            src = st2_dir / f"res{res_id}.bin"
            if not src.exists():
                raise FileNotFoundError(f"Missing st2 resource {src} for {rel_path}")
            payload = src.read_bytes()
            if len(payload) != expected_size:
                raise ValueError(
                    f"Size mismatch for {rel_path}: expected {expected_size}, got {len(payload)}"
                )
            part_b.add_file(f"system/{rel_path}", payload)
            st2_loaded.append({
                "path": f"system/{rel_path}",
                "size": len(payload),
                "sha256": hashlib.sha256(payload).hexdigest(),
            })

    def_prm = build_factory_def_prm(fw_bytes, region=region, model=model)
    if def_prm is not None:
        part_b.add_file("system/T2020_def_prm.dat", def_prm)

    # Partition 3 (C:) = Internal User Storage (Olympus DM-5 standard folders)
    part_c = Fat32Partition(PART3_SECTORS, "OLYMPUS_DM5", part3_lba)
    for folder in [
        "RECORDER",
        "RECORDER/FOLDER_A",
        "RECORDER/FOLDER_B",
        "RECORDER/FOLDER_C",
        "RECORDER/FOLDER_D",
        "RECORDER/FOLDER_E",
        "MUSIC",
        "PODCAST",
        "AUDIBLE",
        "DAISY",
        "PICTURE",
        "TEXT",
        "SCHEDULE",
        "System",
        "System/Update",
    ]:
        part_c.mkdir(folder)

    user_files = 0
    if extra_user_dir is not None and extra_user_dir.exists():
        for p in sorted(extra_user_dir.rglob("*")):
            if p.is_file():
                rel = p.relative_to(extra_user_dir).as_posix()
                part_c.add_file(rel, p.read_bytes())
                user_files += 1

    output_path.parent.mkdir(parents=True, exist_ok=True)
    with open(output_path, "wb") as fp:
        fp.truncate(total_sectors * SECTOR_SIZE)
        fp.seek(0)
        fp.write(build_mbr(part1_lba, part2_lba, part3_lba))
        # Write raw firmware at BOOT_FW_SECTOR
        fp.seek(BOOT_FW_SECTOR * SECTOR_SIZE)
        fp.write(fw_bytes)
        part_a.write_to(fp, part1_lba * SECTOR_SIZE)
        part_b.write_to(fp, part2_lba * SECTOR_SIZE)
        part_c.write_to(fp, part3_lba * SECTOR_SIZE)

    return {
        "output": str(output_path),
        "total_bytes": total_sectors * SECTOR_SIZE,
        "firmware": str(firmware_path),
        "firmware_bytes": len(fw_bytes),
        "firmware_sha256": fw_sha,
        "st2_file_count": len(st2_loaded),
        "user_file_count": user_files,
        "part_a_lba": part1_lba,
        "part_b_lba": part2_lba,
        "part_c_lba": part3_lba,
    }


# LS-100 factory layout (REPORT-LS100-B, MBR template in firmware):
LS100_P0_LBA, LS100_P0_SECTORS = 1, 130945          # raw firmware partition
LS100_B_LBA, LS100_B_SECTORS = 131295, 1048353      # B: system (FAT16 on HW)
LS100_USER_LBA = 1187840                            # user, resized to disk on HW


def _ls100_omf_files(omf_dir: Path) -> List[Tuple[str, bytes]]:
    """Collect (name, payload) for B:/system/omf from `omf_dir`.

    Either a directory of named files (omf_config.bin, omf_dsp.em1, ...)
    or a DM-5-style st2 resource directory (res250.bin manifest + resNNN
    .bin files), in which case only its omf/* entries are taken. The
    LS-100 update package does not carry omf files (they are factory
    B: content; the update engine only copies D:/system/update/omf ->
    B:/system/omf when staged), and OMX_Init fails without
    B:/system/omf/omf_config.bin, so an emulator image needs them from
    somewhere: a dump of a real LS-100 B:, or DM-5 st2 omf files as a
    stand-in (same OMF framework/module set; DSP execution is HLE).
    """
    if (omf_dir / "res250.bin").exists():
        out = []
        for res_id, expected_size, rel_path in parse_st2_manifest(omf_dir):
            if not rel_path.startswith("omf/"):
                continue
            payload = (omf_dir / f"res{res_id}.bin").read_bytes()
            if len(payload) != expected_size:
                raise ValueError(f"Size mismatch for {rel_path}")
            out.append((rel_path[len("omf/"):], payload))
        return out
    return [(p.name, p.read_bytes()) for p in sorted(omf_dir.iterdir())
            if p.is_file() and p.name.startswith("omf_")]


def build_ls100_emmc_image(
    firmware_path: Path,
    output_path: Path,
    user_sectors: int = 262144,
    extra_user_dir: Optional[Path] = None,
    omf_dir: Optional[Path] = None,
) -> dict:
    """Build LS-100 eMMC image with factory partition LBAs.

    B:/user are FAT32 here (builder limitation; hardware B: is FAT16) and
    the user partition is truncated to `user_sectors` for emulator use --
    MBR start LBAs match hardware, sizes for B: match, user size does not.
    B: starts near-empty unless `omf_dir` supplies B:/system/omf files
    (see _ls100_omf_files); without omf_config.bin the firmware prints
    "AudCtrlInitialize : OMX_Init failed." and audio stays uninitialised.
    """
    fw_bytes = firmware_path.read_bytes()
    fw_sectors = (len(fw_bytes) + SECTOR_SIZE - 1) // SECTOR_SIZE
    if fw_sectors > LS100_P0_SECTORS:
        raise ValueError(
            f"Firmware ({len(fw_bytes)} B) exceeds LS-100 p0 capacity "
            f"({LS100_P0_SECTORS * SECTOR_SIZE} B)")
    total_sectors = LS100_USER_LBA + user_sectors

    part_b = Fat32Partition(LS100_B_SECTORS, "LS100_SYS", LS100_B_LBA)
    for d in ["system", "system/update", "system/omf", "system/img",
              "system/checker", "system/alarm"]:
        part_b.mkdir(d)
    omf_files = []
    if omf_dir is not None:
        for name, payload in _ls100_omf_files(Path(omf_dir)):
            part_b.add_file(f"system/omf/{name}", payload)
            omf_files.append(name)
    part_user = Fat32Partition(user_sectors, "OLYMPUS_LS100", LS100_USER_LBA)
    for folder in ["RECORDER"] + [f"RECORDER/FOLDER_{c}" for c in "ABCDEFG"] + \
            ["System", "System/Update"]:
        part_user.mkdir(folder)
    user_files = 0
    if extra_user_dir is not None and extra_user_dir.exists():
        for pth in sorted(extra_user_dir.rglob("*")):
            if pth.is_file():
                part_user.add_file(pth.relative_to(extra_user_dir).as_posix(),
                                   pth.read_bytes())
                user_files += 1

    mbr = bytearray(SECTOR_SIZE)
    for i, (typ, lba, secs) in enumerate([
            (0x06, LS100_P0_LBA, LS100_P0_SECTORS),
            (0x06, LS100_B_LBA, LS100_B_SECTORS),
            (0x0B, LS100_USER_LBA, user_sectors)]):
        struct.pack_into("<BBBBBBBBII", mbr, 446 + 16 * i,
                         0x00, 0xFE, 0xFF, 0xFF, typ, 0xFE, 0xFF, 0xFF, lba, secs)
    mbr[510:512] = b"\x55\xAA"

    output_path.parent.mkdir(parents=True, exist_ok=True)
    with open(output_path, "wb") as fp:
        fp.truncate(total_sectors * SECTOR_SIZE)
        fp.seek(0)
        fp.write(bytes(mbr))
        fp.seek(BOOT_FW_SECTOR * SECTOR_SIZE)
        fp.write(fw_bytes)
        part_b.write_to(fp, LS100_B_LBA * SECTOR_SIZE)
        part_user.write_to(fp, LS100_USER_LBA * SECTOR_SIZE)
    return {
        "output": str(output_path), "device": "ls100",
        "total_bytes": total_sectors * SECTOR_SIZE,
        "firmware": str(firmware_path), "firmware_bytes": len(fw_bytes),
        "firmware_sha256": hashlib.sha256(fw_bytes).hexdigest(),
        "user_file_count": user_files,
        "omf_files": omf_files,
        "part_p0_lba": LS100_P0_LBA, "part_b_lba": LS100_B_LBA,
        "part_user_lba": LS100_USER_LBA,
    }


def main(argv: Optional[List[str]] = None) -> int:
    repo = Path(__file__).resolve().parents[2]
    default_fw = repo / "build/v151/st1/res251.bin"
    default_st2 = repo / "build/v151/st2"
    default_out = repo / "build/emmc_v151.img"

    ap = argparse.ArgumentParser(description="Build virtual eMMC disk image for Olympus DM-5 / LS-100 emulator")
    ap.add_argument("--device", default="dm5", choices=("dm5", "ls100"))
    ap.add_argument("--fw", type=Path, default=None, help="Path to firmware .bin")
    ap.add_argument("--st2-dir", type=Path, default=default_st2, help="Path to extracted st2 directory")
    ap.add_argument("--no-st2", action="store_true", help="Do not populate st2 files")
    ap.add_argument("--user-dir", type=Path, default=None, help="Optional directory copied onto C:/")
    ap.add_argument("--omf-dir", type=Path, default=None,
                    help="LS-100 only: directory of omf_* files (or DM-5 st2 dir) "
                         "to populate B:/system/omf; needed for OMX_Init")
    ap.add_argument("-o", "--output", type=Path, default=None, help="Output raw eMMC image path")
    ap.add_argument(
        "--region",
        choices=sorted(REGION_CODES.keys()),
        default="us",
        help="Factory region / default language for B:/system/T2020_def_prm.dat (default: us = English)",
    )
    ap.add_argument(
        "--model",
        default="DM-5",
        help="8-char factory model ID in B:/system/T2020_def_prm.dat (default: DM-5)",
    )
    ap.add_argument("--json", action="store_true", help="Print build metadata as JSON")
    args = ap.parse_args(argv)

    if args.device == "ls100":
        info = build_ls100_emmc_image(
            firmware_path=args.fw or repo / "build/ls100/st1/t4018_firm.bin",
            output_path=args.output or repo / "build/emmc_ls100.img",
            extra_user_dir=args.user_dir, omf_dir=args.omf_dir)
        print(json.dumps(info, indent=2) if args.json else
              f"Built {info['output']} ({info['total_bytes'] // (1024*1024)} MiB)")
        return 0
    info = build_emmc_image(
        firmware_path=args.fw or default_fw,
        st2_dir=None if args.no_st2 else args.st2_dir,
        output_path=args.output or default_out,
        extra_user_dir=args.user_dir,
        region=args.region,
        model=args.model,
    )
    if args.json:
        print(json.dumps(info, indent=2))
    else:
        print(
            f"Built {info['output']} ({info['total_bytes'] // (1024*1024)} MiB): "
            f"fw={info['firmware_bytes']} B, st2={info['st2_file_count']} files"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
