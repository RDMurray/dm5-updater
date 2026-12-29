#!/usr/bin/env python3
"""
Extract stock Olympus DM-5 firmware (`res251.bin`) and optional `st2` system assets
from the official Olympus Windows updater EXE (`DM4_5_FWUPDATE_V151.exe` or
`DM3_5_FWUPDATE_V130.exe`) or an extracted Stage-1 executable (`res148.bin`).

Pure Python (standard library only) — zero external dependencies.

Outputs (by default under `build/v151/`):
  - `build/v151/st1/res251.bin`   (SHA-256 verified stock firmware image)
  - `build/v151/st2/res<id>.bin`  (all 284+ system partition BIN resources for QEMU)
  - `build/v151/st2/manifest.txt`
"""

from __future__ import annotations

import argparse
import hashlib
import struct
import sys
from pathlib import Path
from typing import Dict, List, Optional, Tuple

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_OUT_DIR = REPO_ROOT / "build" / "v151"
DEFAULT_FW_V151 = DEFAULT_OUT_DIR / "st1" / "res251.bin"
DEFAULT_ST2_DIR = DEFAULT_OUT_DIR / "st2"

# LS-100 v1.40: single-stage updater, firmware is BIN/251 directly
# (t4018_firm.bin), no st1/st2 nesting. Verified REPORT-LS100-A.
LS100_FIRMWARE: Dict[str, dict] = {
    "1.40": {
        "fw_size": 16438284,
        "fw_sha256": "8be8db7e95d83dd65db5b75323a2a1165bfe4de945bfc69aa646fecd1700baa3",
        "installer_size": 17559552,
        "installer_sha256": "4f16993cdf6308341e77c362a35b643ca4a479ab36c3ad5018cb2b2ef1c266a3",
        "fw_id": 251,
        "fw_name": "t4018_firm.bin",
    },
}

KNOWN_FIRMWARE: Dict[str, dict] = {
    "1.51": {
        "fw_size": 14619660,
        "fw_sha256": "d61c30b2bd1973f9ae43f72286cad16d26bb79fbfaa09bf3d64e9306ebcd640b",
        "installer_size": 59408384,
        "installer_sha256": "222b4850c5c39f50f2e3c6dc198306b47ec246540efbbbefaf978e5fa8198212",
        "st1_id": 148,
        "st2_id": 149,
        "fw_id": 251,
    },
    "1.30": {
        "fw_size": 14242828,
        "fw_sha256": "1a47a53e0913efe23b78a89a48d5458b2b98b2b1455f266c55449b5c786410e9",
        "installer_size": 49221632,
        "installer_sha256": "4104d0e736eab8a80bbe2e3ca867aff9e59de1d7d7b361a7642b182b0cc7cd8c",
        "st1_id": 148,
        "st2_id": 149,
        "fw_id": 251,
    },
}


class PeResourceReader:
    """Minimal pure-stdlib PE32 `.rsrc` resource directory reader."""

    def __init__(self, data: bytes):
        if len(data) < 0x40 or data[:2] != b"MZ":
            raise ValueError("Not a valid PE/MZ executable")
        pe_off = struct.unpack_from("<I", data, 0x3C)[0]
        if pe_off + 24 > len(data) or data[pe_off : pe_off + 4] != b"PE\x00\x00":
            raise ValueError("Missing PE signature")

        num_sections = struct.unpack_from("<H", data, pe_off + 6)[0]
        opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
        sec_off = pe_off + 24 + opt_size

        self.data = data
        self.sections: List[Tuple[str, int, int, int, int]] = []
        self.rsrc_off: Optional[int] = None
        for i in range(num_sections):
            off = sec_off + 40 * i
            raw = data[off : off + 40]
            name = raw[:8].rstrip(b"\x00").decode("ascii", errors="replace")
            vsize, vaddr, rawsize, rawptr = struct.unpack_from("<IIII", raw, 8)
            self.sections.append((name, vaddr, vsize, rawptr, rawsize))
            if name == ".rsrc":
                self.rsrc_off = rawptr

        if self.rsrc_off is None:
            raise ValueError("PE executable has no .rsrc section")

    def _rva_to_off(self, rva: int) -> int:
        for _, vaddr, vsize, rawptr, rawsize in self.sections:
            span = max(vsize, rawsize)
            if vaddr <= rva < vaddr + span:
                return rawptr + (rva - vaddr)
        raise ValueError(f"RVA 0x{rva:x} not mapped in any PE section")

    def _read_name(self, name_or_id: int) -> str:
        assert self.rsrc_off is not None
        if name_or_id & 0x80000000:
            str_off = self.rsrc_off + (name_or_id & 0x7FFFFFFF)
            char_len = struct.unpack_from("<H", self.data, str_off)[0]
            raw = self.data[str_off + 2 : str_off + 2 + char_len * 2]
            return raw.decode("utf-16le", errors="replace")
        return str(name_or_id)

    def _walk(
        self, dir_off: int, type_label: Optional[str] = None, res_name: Optional[str] = None
    ) -> List[Tuple[str, str, int, int]]:
        assert self.rsrc_off is not None
        n_named, n_id = struct.unpack_from("<HH", self.data, dir_off + 12)
        out: List[Tuple[str, str, int, int]] = []
        for i in range(n_named + n_id):
            eoff = dir_off + 16 + 8 * i
            name_or_id, target = struct.unpack_from("<II", self.data, eoff)
            label = self._read_name(name_or_id)
            is_dir = (target & 0x80000000) != 0
            rel = target & 0x7FFFFFFF
            if is_dir:
                if type_label is None:
                    out.extend(self._walk(self.rsrc_off + rel, label, None))
                else:
                    out.extend(
                        self._walk(
                            self.rsrc_off + rel,
                            type_label,
                            res_name if res_name is not None else label,
                        )
                    )
            else:
                data_rva, size, _cp, _res = struct.unpack_from("<IIII", self.data, self.rsrc_off + rel)
                out.append(
                    (
                        type_label or "",
                        res_name if res_name is not None else label,
                        data_rva,
                        size,
                    )
                )
        return out

    def list_bin_resources(self) -> List[Tuple[str, int, int]]:
        """Return [(res_id, data_rva, size), ...] for all custom `BIN` resources."""
        assert self.rsrc_off is not None
        return [
            (name, rva, size)
            for tlabel, name, rva, size in self._walk(self.rsrc_off)
            if tlabel == "BIN"
        ]

    def get_resource_bytes(self, rva: int, size: int) -> bytes:
        off = self._rva_to_off(rva)
        return self.data[off : off + size]

    def get_bin(self, res_id: int) -> bytes:
        want = str(res_id)
        for name, rva, size in self.list_bin_resources():
            if name == want:
                return self.get_resource_bytes(rva, size)
        raise KeyError(f"BIN resource {res_id} not found")


def _sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _detect_version(source_bytes: bytes) -> Optional[str]:
    digest = _sha256(source_bytes)
    size = len(source_bytes)
    for ver, meta in KNOWN_FIRMWARE.items():
        if size == meta["installer_size"] and digest == meta["installer_sha256"]:
            return ver
        if size == meta["fw_size"] and digest == meta["fw_sha256"]:
            return ver
    return None


def _write_bin_dir(pe: PeResourceReader, out_dir: Path, source_label: str) -> int:
    out_dir.mkdir(parents=True, exist_ok=True)
    items = pe.list_bin_resources()
    rows: List[Tuple[str, int, int, str]] = []
    for name, rva, size in items:
        blob = pe.get_resource_bytes(rva, size)
        (out_dir / f"res{name}.bin").write_bytes(blob)
        rows.append((name, rva, size, _sha256(blob)))
    rows.sort(key=lambda r: (0, int(r[0])) if r[0].isdigit() else (1, r[0]))
    manifest_lines = [f"source: {source_label}"]
    for name, rva, size, sha in rows:
        manifest_lines.append(f"BIN\t{name}\tRVA=0x{rva:x}\tsize={size}\tsha256={sha}")
    (out_dir / "manifest.txt").write_text("\n".join(manifest_lines) + "\n", encoding="utf-8")
    return len(rows)


def extract_fw_bytes(source_path: Path, verify: bool = True) -> Tuple[bytes, Optional[str]]:
    """Extract raw `res251.bin` firmware bytes from an Olympus installer, st1 exe, or raw image."""
    raw = source_path.read_bytes()
    ver = _detect_version(raw)
    if ver is not None and len(raw) == KNOWN_FIRMWARE[ver]["fw_size"]:
        return raw, ver

    pe = PeResourceReader(raw)
    bin_ids = {name for name, _, _ in pe.list_bin_resources()}
    if "148" in bin_ids:
        if verify and ver is None:
            raise ValueError(
                f"Installer {source_path} does not match known Olympus DM-5 1.30 or 1.51 SHA-256 "
                f"(size={len(raw)}, sha256={_sha256(raw)}). Pass --no-verify to override."
            )
        st1_pe = PeResourceReader(pe.get_bin(148))
        fw_bytes = st1_pe.get_bin(251)
    elif "251" in bin_ids:
        fw_bytes = pe.get_bin(251)
    else:
        raise ValueError(f"Could not find BIN/148 (outer installer) or BIN/251 (st1) in {source_path}")

    fw_ver = _detect_version(fw_bytes)
    if verify and fw_ver is None:
        raise ValueError(
            f"Extracted res251.bin failed SHA-256 verification "
            f"(size={len(fw_bytes)}, sha256={_sha256(fw_bytes)})"
        )
    return fw_bytes, fw_ver


def extract_installer(
    source_path: Path,
    out_dir: Path = DEFAULT_OUT_DIR,
    with_st2: bool = True,
    verify: bool = True,
) -> dict:
    """Extract `st1/res251.bin` and optionally `st2/res*.bin` + `manifest.txt` into `out_dir`."""
    raw = source_path.read_bytes()
    ver = _detect_version(raw)

    st1_dir = out_dir / "st1"
    st1_dir.mkdir(parents=True, exist_ok=True)
    fw_out = st1_dir / "res251.bin"
    st2_count = 0

    if ver is not None and len(raw) == KNOWN_FIRMWARE[ver]["fw_size"]:
        fw_out.write_bytes(raw)
        return {
            "source": str(source_path),
            "version": ver,
            "fw_path": str(fw_out),
            "fw_bytes": len(raw),
            "fw_sha256": _sha256(raw),
            "st2_dir": None,
            "st2_resources": 0,
        }

    pe = PeResourceReader(raw)
    bin_ids = {name for name, _, _ in pe.list_bin_resources()}

    if "148" in bin_ids:
        if verify and ver is None:
            raise ValueError(
                f"Installer {source_path} does not match known Olympus DM-5 1.30 or 1.51 SHA-256 "
                f"(size={len(raw)}, sha256={_sha256(raw)}). Pass --no-verify to override."
            )
        st1_pe = PeResourceReader(pe.get_bin(148))
        fw_bytes = st1_pe.get_bin(251)
        if with_st2 and "149" in bin_ids:
            st2_pe = PeResourceReader(pe.get_bin(149))
            st2_count = _write_bin_dir(st2_pe, out_dir / "st2", f"{source_path.name}:BIN/149")
    elif "251" in bin_ids:
        fw_bytes = pe.get_bin(251)
    else:
        raise ValueError(f"Could not find BIN/148 (outer installer) or BIN/251 (st1) in {source_path}")

    fw_ver = _detect_version(fw_bytes)
    if verify and fw_ver is None:
        raise ValueError(
            f"Extracted res251.bin failed SHA-256 verification "
            f"(size={len(fw_bytes)}, sha256={_sha256(fw_bytes)})"
        )
    fw_out.write_bytes(fw_bytes)

    return {
        "source": str(source_path),
        "version": fw_ver,
        "fw_path": str(fw_out),
        "fw_bytes": len(fw_bytes),
        "fw_sha256": _sha256(fw_bytes),
        "st2_dir": str(out_dir / "st2") if st2_count else None,
        "st2_resources": st2_count,
    }


def extract_ls100_installer(
    source_path: Path,
    out_dir: Path,
    verify: bool = True,
) -> dict:
    """Extract LS-100 `t4018_firm.bin` (BIN/251) from LS100_FWUPDATE_V140.exe."""
    raw = source_path.read_bytes()
    meta = LS100_FIRMWARE["1.40"]
    if len(raw) == meta["fw_size"] and _sha256(raw) == meta["fw_sha256"]:
        fw_bytes = raw
    else:
        if verify and not (len(raw) == meta["installer_size"]
                           and _sha256(raw) == meta["installer_sha256"]):
            raise ValueError(
                f"Installer {source_path} does not match known LS-100 v1.40 "
                f"SHA-256 (size={len(raw)}, sha256={_sha256(raw)}). "
                f"Pass --no-verify to override.")
        fw_bytes = PeResourceReader(raw).get_bin(meta["fw_id"])
    if verify and _sha256(fw_bytes) != meta["fw_sha256"]:
        raise ValueError(
            f"Extracted t4018_firm.bin failed SHA-256 verification "
            f"(size={len(fw_bytes)}, sha256={_sha256(fw_bytes)})")
    st1_dir = out_dir / "st1"
    st1_dir.mkdir(parents=True, exist_ok=True)
    fw_out = st1_dir / meta["fw_name"]
    fw_out.write_bytes(fw_bytes)
    return {
        "source": str(source_path), "version": "1.40",
        "fw_path": str(fw_out), "fw_bytes": len(fw_bytes),
        "fw_sha256": _sha256(fw_bytes), "st2_dir": None, "st2_resources": 0,
    }


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(
        description="Extract Olympus DM-5 / LS-100 firmware from the official Windows updater EXE"
    )
    ap.add_argument(
        "installer",
        type=Path,
        help="Path to DM4_5_FWUPDATE_V151.exe, DM3_5_FWUPDATE_V130.exe, "
             "LS100_FWUPDATE_V140.exe, or extracted res148.bin",
    )
    ap.add_argument("--device", default="dm5", choices=("dm5", "ls100"),
                    help="Target device (default: dm5)")
    ap.add_argument("-o", "--out-dir", type=Path, default=None)
    ap.add_argument("--st1-only", action="store_true", help="Extract only st1/res251.bin (skip st2 assets)")
    ap.add_argument("--no-verify", action="store_true", help="Skip SHA-256 verification against known stock hashes")
    args = ap.parse_args(argv)

    out_dir = args.out_dir or (
        REPO_ROOT / "build" / "ls100" if args.device == "ls100" else DEFAULT_OUT_DIR)
    if args.device == "ls100":
        info = extract_ls100_installer(args.installer, out_dir,
                                       verify=not args.no_verify)
    else:
        info = extract_installer(
            source_path=args.installer,
            out_dir=out_dir,
            with_st2=not args.st1_only,
            verify=not args.no_verify,
        )
    ver_lbl = info["version"] or "unknown"
    print(
        f"Extracted {args.device} v{ver_lbl}: {info['fw_path']} "
        f"({info['fw_bytes']} B, sha256={info['fw_sha256'][:16]}...)"
    )
    if info["st2_dir"]:
        print(f"Extracted {info['st2_resources']} st2 BIN resources to {info['st2_dir']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
