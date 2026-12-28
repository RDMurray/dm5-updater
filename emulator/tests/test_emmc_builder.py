import hashlib
import struct
import tempfile
import unittest
from pathlib import Path
import sys

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "emulator" / "tools"))

import build_emmc_image as emmc  # noqa: E402


def _read_fat32_dir(img: bytes, part_lba: int, cluster: int) -> dict:
    """Minimal FAT32 directory parser to independently verify our generated image."""
    base = part_lba * 512
    bps, spc, rsvd, nfats = struct.unpack_from("<HBHB", img, base + 11)
    fat_sz = struct.unpack_from("<I", img, base + 36)[0]
    data_start = base + (rsvd + nfats * fat_sz) * bps
    fat_start = base + rsvd * bps
    csize = bps * spc

    def read_chain(start_c: int) -> bytes:
        out = bytearray()
        c = start_c
        while 2 <= c < 0x0FFFFFF8:
            off = data_start + (c - 2) * csize
            out.extend(img[off : off + csize])
            c = struct.unpack_from("<I", img, fat_start + c * 4)[0] & 0x0FFFFFFF
        return bytes(out)

    raw = read_chain(cluster)
    lfn_parts = {}
    entries = {}
    for i in range(0, len(raw), 32):
        e = raw[i : i + 32]
        if e[0] == 0x00:
            break
        if e[0] == 0xE5:
            lfn_parts.clear()
            continue
        attr = e[11]
        if attr == 0x0F:
            seq = e[0] & 0x3F
            chars = (
                list(struct.unpack_from("<5H", e, 1))
                + list(struct.unpack_from("<6H", e, 14))
                + list(struct.unpack_from("<2H", e, 28))
            )
            lfn_parts[seq] = "".join(chr(u) for u in chars if u not in (0x0000, 0xFFFF))
            continue
        if attr & 0x08:
            lfn_parts.clear()
            continue
        if lfn_parts:
            name = "".join(lfn_parts[k] for k in sorted(lfn_parts))
            lfn_parts.clear()
        else:
            stem = e[0:8].decode("ascii").rstrip()
            ext = e[8:11].decode("ascii").rstrip()
            name = f"{stem}.{ext}" if ext else stem
        hi = struct.unpack_from("<H", e, 20)[0]
        lo = struct.unpack_from("<H", e, 26)[0]
        size = struct.unpack_from("<I", e, 28)[0]
        first_c = (hi << 16) | lo
        entries[name.lower()] = {
            "name": name,
            "attr": attr,
            "cluster": first_c,
            "size": size,
            "read": lambda fc=first_c, sz=size: read_chain(fc)[:sz] if fc else b"",
        }
    return entries


class TestEmmcBuilder(unittest.TestCase):
    def test_build_and_verify_v151_image(self):
        fw = REPO_ROOT / "agent-trees/run-DM5-F/downloads/v151_extracted/st1_extracted/res251.bin"
        st2 = REPO_ROOT / "agent-trees/run-DM5-F/downloads/v151_extracted/st2_extracted"
        if not fw.exists() or not st2.exists():
            self.skipTest("v1.51 firmware/st2 assets not present")

        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "emmc_test.img"
            info = emmc.build_emmc_image(fw, st2, out)
            self.assertEqual(info["st2_file_count"], 284)
            self.assertEqual(info["firmware_bytes"], fw.stat().st_size)

            img = out.read_bytes()
            # Check MBR signature
            self.assertEqual(img[510:512], b"\x55\xAA")
            # Check embedded raw firmware at sector 1 matches verbatim
            fw_raw = fw.read_bytes()
            self.assertEqual(
                hashlib.sha256(img[512 : 512 + len(fw_raw)]).hexdigest(),
                info["firmware_sha256"],
            )

            # Traverse Partition 2 (B: system): B:/system/omf/omf_config.txt and B:/system/alarm/AlarmOpening.wav
            root_b = _read_fat32_dir(img, emmc.PART2_LBA, 2)
            self.assertIn("system", root_b)
            sys_dir = _read_fat32_dir(img, emmc.PART2_LBA, root_b["system"]["cluster"])
            self.assertIn("omf", sys_dir)
            self.assertIn("alarm", sys_dir)
            self.assertIn("nuance", sys_dir)
            self.assertIn("ol_guide", sys_dir)
            self.assertIn("t2020_def_prm.dat", sys_dir)
            def_prm = sys_dir["t2020_def_prm.dat"]["read"]()
            self.assertEqual(def_prm[0x34:0x3C], b"DM-5    ")

            omf_dir = _read_fat32_dir(img, emmc.PART2_LBA, sys_dir["omf"]["cluster"])
            self.assertIn("omf_config.txt", omf_dir)
            self.assertIn("omf_dsp.em1", omf_dir)
            self.assertEqual(
                omf_dir["omf_config.txt"]["read"](),
                (st2 / "res523.bin").read_bytes(),
            )
            self.assertEqual(
                omf_dir["omf_dsp.em1"]["read"](),
                (st2 / "res524.bin").read_bytes(),
            )

            # Check Partition 1 (A: boot) exists
            root_a = _read_fat32_dir(img, emmc.PART1_LBA, 2)
            self.assertIn("system", root_a)

            # Check Partition 3 (C: internal user storage) folders exist including FOLDER_A..E
            root_c = _read_fat32_dir(img, emmc.PART3_LBA, 2)
            for expected in ("recorder", "music", "podcast", "daisy", "system"):
                self.assertIn(expected, root_c)
            rec_dir = _read_fat32_dir(img, emmc.PART3_LBA, root_c["recorder"]["cluster"])
            for fld in ("folder_a", "folder_b", "folder_c", "folder_d", "folder_e"):
                self.assertIn(fld, rec_dir)


if __name__ == "__main__":
    unittest.main()
