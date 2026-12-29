# REPORT-DM5-F — Surviving copies of Olympus DM-series firmware updaters

**Agent:** DM5-F · **Date:** 2026-11-26 · **Status:** complete

## Goal

Find surviving copies of Olympus DM-series firmware updaters — especially a newer
DM-5 version and any DM-5 Mac updater — verify them, and do a first-pass comparison
against the known v1.30 updater so Robbie can write a Linux updater from a clear
specification of the update mechanism. This is UNRELATED to the PacMate Omni and
BrailleNote Apex projects.

Baseline for comparison (DM5-A): `DM3_5_FWUPDATE_V130.exe`, 49,221,632 bytes,
SHA-256 `4104d0e736eab8a80bbe2e3ca867aff9e59de1d7d7b361a7642b182b0cc7cd8c`,
firmware `t2020_firm.bin` 14,242,828 bytes, SHA-256
`1a47a53e0913efe23b78a89a48d5458b2b98b2b1455f266c55449b5c786410e9`, Ver 1.300.
Trigger: SCSI vendor commands `E4 00` then `E4 03` via `IOCTL_SCSI_PASS_THROUGH`
(primary), safe-removal eject via `CM_Request_Device_EjectA` (secondary).

## 1. Headline results

| File | Found? | How verified |
|---|---|---|
| `DM4_5_FWUPDATE_V151.exe` (Windows, v1.51) | **YES — downloaded** | Live Olympus URL is dead (404 on support.jp.omsystem.com), but the Wayback Machine holds three 200 captures with identical SHA-1 digest `VCSWGIY3ZH5EQXSYXAMAD3LITV2MDTQF`. Downloaded from the 2021-03-23 capture. 59,408,384 bytes, PE32 GUI, SHA-256 `222b4850c5c39f50f2e3c6dc198306b47ec246540efbbbefaf978e5fa8198212`. |
| `DM4_5_FWUPDATE_V151.dmg` (Mac, v1.51) | **Filename verified, file NOT found** | The filename is genuine: the archived Olympus download page `mac_index.cfm` (snapshot 2013-03-16) links exactly `DM4_5_FWUPDATE_V151.dmg`. But no archive holds the file itself — see §4. |
| `DM3_5_FWUPDATE_V130.dmg` (Mac, v1.30) | **Filename verified, file NOT found** | Linked from archived `mac_index.cfm` (2012-03-15), "approx. 27.5MB". No Wayback capture of the file; live site 404. |
| `DM4_5_FWUPDATE_V150.exe` (Windows, v1.50) | **NOT found** | Only redirect/404 captures in Wayback (both olympus.co.jp and cs.olympus-imaging.jp). No 200 capture anywhere. |
| `DM2_4_FWUPDATE_V120_Win.zip` / `.exe` / `_Mac.zip` / `.dmg` (DM-2/DM-4) | **NOT found** | See §5. Filenames are documented in the 17 June 2011 Olympus Imaging America instructions, but no surviving copy was located. |

## 2. `DM4_5_FWUPDATE_V151.exe` — provenance and inventory

- **Live URL (dead):** `https://www.olympus.co.jp/en/support/imsg/npls/download/software/dm5/files/DM4_5_FWUPDATE_V151.exe`
  redirects (Netlify → CloudFront) to `support.jp.omsystem.com/...` and returns **404**.
  The 5,042-byte 404 page was discarded, not kept.
- **Wayback captures (all 200, same SHA-1 `VCSWGIY3ZH5EQXSYXAMAD3LITV2MDTQF`):**
  `20150924053647` (www.olympus.co.jp, http), `20160707211500`
  (cs.olympus-imaging.jp, http), `20210323204504` (cs.olympus-imaging.jp, https).
  Downloaded from the last: `https://web.archive.org/web/20210323204504id_/https://cs.olympus-imaging.jp/en/support/imsg/npls/download/software/dm5/files/DM4_5_FWUPDATE_V151.exe`
- **Local file:** `~/workspace/agent-trees/run-DM5-F/downloads/DM4_5_FWUPDATE_V151.exe` —
  59,408,384 bytes, PE32 GUI (Intel 80386, 4 sections),
  SHA-256 `222b4850c5c39f50f2e3c6dc198306b47ec246540efbbbefaf978e5fa8198212`.
- **Extraction:** same method as DM5-A (custom `BIN` resources; script
  `~/workspace/agent-trees/run-DM5-F/extract_bin_resources.py`, pefile-based).
  Extracted to `downloads/v151_extracted/` (outer) and `st1_extracted/` /
  `st2_extracted/` (inner stages).

### Outer EXE inventory (compare DM5-A §Phase 0 for v1.30)

| Res | File | Size (bytes) | SHA-256 (prefix) | vs v1.30 |
|---|---|---|---|---|
| 148 | `st1Updata.exe` | 15,872,000 | `8d5a24265a1700b8…` | changed (was 15,486,976) |
| 149 | `st2Updata.exe` | 42,344,448 | `92604ced9a09d773…` | changed (was 32,542,720) |
| 136 | `OlyGloss.dll` | 389,120 | `a88e077eef111023…` | **identical** |
| 155 | `DSSCancel.dll` | 139,264 | `f800feacca931be9…` | **identical** |
| 137 | `FWUPDATE.INI` | 215 | `ce69a71f7adf357b…` | sizes differ (was 215 — same size, content updated: `IdBinSt1UpdataExe=15872000, IdBinSt2UpdataExe=42344448`) |
| 139 | `Glossaries.txt` | 29,344 | `5be5e4dc1b24c360…` | changed |
| 146/147 | Wizard JPGs | 72,859 / 83,695 | same prefixes as v1.30 | **identical** |

### st1 (firmware stage) — `res148.bin`

- `FwUpDate.ini` (res 204): `DeviceID=15, Type=FACTORY, Target=FIRM,
  TargetModel=, Version=1.51` — same structure as v1.30, version bumped.
- Manifest (res 250): `251 14619660 t2020_firm.bin`.
- **Firmware (res 251) `t2020_firm.bin`: 14,619,660 bytes** (v1.30: 14,242,828;
  +376,832), SHA-256
  `d61c30b2bd1973f9ae43f72286cad16d26bb79fbfaa09bf3d64e9306ebcd640b`
  (v1.30: `1a47a53e…410e9`). First word `77 00 00 eb` — same ARM reset-vector `BL`.
  Version strings `Ver 1.510` present. Update path unchanged:
  `D:/system/update/t2020_firm.bin`.
- **Firmware comparison v1.30 → v1.51:** 80.3% of bytes differ across the common
  prefix and the common prefix is only 3,493 bytes — but **94% of strings are
  shared** (24,748 of ~26,300). The images are the same codebase rebuilt and
  re-laid-out (new features, different link order), not different content.
  v1.51-only strings include the Accessibility-mode source path
  (`D:\work\T2020_release\build\olympus\source\application\preference\PrefAccessibility.c`;
  build dir changed from `T2020_120` to `T2020_release`) and `DssFinalize`.
  Update-engine strings are present in both: `DssDecryptFileProc`,
  `TrgtCtrlBeginUpdateRequest`, `eMMC Boot Start`, `D:/system/update/t2020_firm.bin`.
- **Trigger first-pass (statics only, no Ghidra run):** the mechanism looks
  **unchanged**. Same C++ classes (`CScsiCommand`, `CScsiCommandIF`,
  `CScsiCommandSpti`), same `CM_Request_Device_EjectA` import, same
  `DeviceIoControl` / `SetupDi*` imports, same error string
  *"Cannot start to update. \nOnce unplug the device, please try to update
  again."* Import-table diff vs v1.30 st1: identical DLL set; v1.51 adds only
  `LoadLibraryExA` and `SetTimer`. `.text` grew 311,165 → 316,125 bytes
  (different hash, as expected for a rebuild). **Flag for follow-up:** a deep
  RE pass should confirm the E4 00/E4 03 CDBs and timeouts are byte-identical;
  first-pass evidence says yes, it is not proven.

### st2 (filesystem-content stage) — `res149.bin`

- Manifest (res 250): **283 files** (v1.30: 239). 191 paths common, 92 new in
  v1.51, 48 removed, 26 same-path files changed size. Total payload
  41,042,835 bytes (v1.30: 31,053,136). New content is mostly alarm WAVs
  (`alarm\AlarmC.wav` …) and updated Nuance ASR `.ctx` models and `OL_GUIDE`
  files — consistent with the 1.40/1.50 changelog (Accessibility mode, DAISY
  fixes). No firmware image in st2 (same as v1.30).

## 3. DM-5 firmware version history (from archived Olympus download pages)

Source: archived `mac_index.cfm` (2013-03-16) and `win_index.cfm` (2015-04-03),
`http://www.olympus.co.jp/en/support/imsg/npls/download/software/dm5/`.
Both pages carry the same changelog table (version → previous version, changes):

| Version | Date | Changes (as published) |
|---|---|---|
| 1.00 / 1.01 | — | Supports system standby mode when power is off; reads aloud date/time in schedule; increased guidance/beep volume; text-speech character code selectable; DAISY playback skip mode selectable. |
| 1.10 | Feb. 2011 | USB microphone / Speaker support; voice-keyword, voice-memo and audio-file schedule functions; volume setting improvement for text speech. |
| 1.20 | May 2011 | DAISY resume-from-stop-position and bookmark-at-exact-position. |
| 1.30 | Oct. 2011 | Up to 99 bookmarks on a DAISY content; improved system stability with many files stored; fixed timer recording finishing early on "Every Week". (DAISY-focused for DM-5.) |
| 1.40 | Apr. 2012 | "Accessibility" mode added; additional "Skip Mode" modes; fixed DAISY text display and ending-logo-sound issues. |
| 1.50 | Jul. 2012 | (Changelog entry present; the change text on the page sits under 1.51 — see note.) |
| 1.51 | Sep. 2012 | Improved the playback stability of DAISY contents. |

Note on 1.50 vs 1.51: the page's changelog layout pairs each version with the
changes listed beneath it; the only change line attached to the 1.51 entry is
"Improved the playback stability of DAISY contents." No separate change text
was recovered for 1.50 itself. The update is performed twice (st1 then st2),
per the wizard, on both platforms.

## 4. The Mac DMG updaters — filenames verified, files not found

- **`DM3_5_FWUPDATE_V130.dmg`** — linked from archived `mac_index.cfm`
  (2012-03-15): `href="/en/support/imsg/npls/download/software/dm5/files/DM3_5_FWUPDATE_V130.dmg"`,
  described on the page as approx. 27.5 MB. Filename verified by that
  contemporary Olympus page.
- **`DM4_5_FWUPDATE_V151.dmg`** — linked from archived `mac_index.cfm`
  (2013-03-16). This verifies the name that was previously only a guess: the
  pattern holds (1.30 → `DM3_5_` prefix, 1.50/1.51 → `DM4_5_` prefix).
  Filename verified; the file itself was not recovered.
- **Where the file was looked for (all negative):**
  - Wayback Machine CDX: no captures of either `.dmg` URL on `olympus.co.jp`
    or `cs.olympus-imaging.jp` (exact-URL queries return `[]`); a prefix scan
    of the whole `.../dm5/files/` directory for 200s returns only the V151
    `.exe` — the DMGs were never captured.
  - Live OM System site (`support.jp.omsystem.com/.../dm5/files/`): 404 for
    `DM4_5_FWUPDATE_V151.dmg`, `DM3_5_FWUPDATE_V130.dmg`,
    `DM4_5_FWUPDATE_V150.dmg`.
  - Common Crawl indexes `CC-MAIN-2026-30` and `CC-MAIN-2024-10`: "No Captures
    found" for the V151 dmg URL (one earlier CC-MAIN-2025-30 query 504'd).
  - Web search for the exact filenames `"DM4_5_FWUPDATE_V151.dmg"` /
    `"DM3_5_FWUPDATE_V130.dmg"`: no indexed copy anywhere (results are all
    Yamaha DM5 mixing-console noise).
  - archive.org advancedsearch for `DM4_5_FWUPDATE`: 0 results.
  - iDictate blog (now suspended; Wayback captures 2015–2019 read): the
    v1.30 post (2011-11-11) and the July 2011 how-to post link only to the
    Olympus index pages (`mac_index.cfm` / `win_index.cfm`), never directly
    to a file. The `mac_update.cfm` download page itself has no Wayback
    captures.
- **Consequence for the spec:** the Mac updater's contents are unrecoverable
  from public archives. The Windows v1.51 updater (recovered above) is the
  newest obtainable reference. Whether the Mac updater wraps the same
  `t2020_firm.bin` and the same trigger (or a Mac-native one) is **unknown**
  and cannot be answered without a copy. If Robbie or anyone has the DMG on
  disk, its firmware .bin should be extracted and hashed against the
  1.51 `d61c30b2…` value above.

## 5. DM-2/DM-4 files — not found

Filenames (from the brief, documented in the Olympus Imaging America firmware
update document dated 17 June 2011): `DM2_4_FWUPDATE_V120_Win.zip`,
`DM2_4_FWUPDATE_V120.exe`, `DM2_4_FWUPDATE_V120_Mac.zip`,
`DM2_4_FWUPDATE_V120.dmg`. These are for the DM-2/DM-4, a different (older)
model line from the DM-3/DM-5, so they are comparison material only.

Search trail (all negative):
- Wayback CDX, exact-filename filter queries: `getolympus.com/*` and
  `cs.olympus-imaging.jp/*` return `[]`; `olympusamerica.com/*` and
  `olympus.co.jp/*` domain-wide filtered scans time out (504) — the index
  cannot answer a domain-wide filename filter in reasonable time.
- Targeted CDX filter on `olympusamerica.com/cpg_section/*` for each of the
  four filenames: `DM2_4_FWUPDATE_V120.exe` → no match;
  `DM2_4_FWUPDATE_V120_Win.zip` → `[]`; `DM2_4_FWUPDATE_V120_Mac.zip` →
  no match; `DM2_4_FWUPDATE_V120.dmg` → `[]`. All four completed with no
  capture.
- Web search for the exact filenames: no downloadable copy surfaced; results
  are the DM-4/DM-2 user manual (archive.org manuallib) and unrelated
  Yamaha/AudioControl "DM series" pages.
- archive.org advancedsearch: no DM2_4 hits (same query family as §4).
- The 17 June 2011 document itself was not re-located in this session
  (Manualzz search surfaced the DM-4/DM-2 user manual, not the firmware
  instructions); the filenames rest on the brief's citation of it.

**No surviving DM-2/DM-4 updater copy was found.**

## 6. Files delivered

- `~/workspace/agent-trees/run-DM5-F/downloads/DM4_5_FWUPDATE_V151.exe` —
  59,408,384 bytes, SHA-256
  `222b4850c5c39f50f2e3c6dc198306b47ec246540efbbbefaf978e5fa8198212`
  (Wayback 2021-03-23 capture of the official Olympus file).
- `~/workspace/agent-trees/run-DM5-F/downloads/v151_extracted/` — outer BIN
  resources (`res148.bin` = st1Updata.exe, `res149.bin` = st2Updata.exe,
  `manifest.txt` with full SHA-256 list).
- `~/workspace/agent-trees/run-DM5-F/downloads/v151_extracted/st1_extracted/res251.bin` —
  **v1.51 firmware `t2020_firm.bin`, 14,619,660 bytes**, SHA-256
  `d61c30b2bd1973f9ae43f72286cad16d26bb79fbfaa09bf3d64e9306ebcd640b`.
- `~/workspace/agent-trees/run-DM5-F/downloads/v151_extracted/st2_extracted/` —
  st2 BIN resources including `res250.bin` (284-line manifest).
- `~/workspace/agent-trees/run-DM5-F/extract_bin_resources.py` — pefile-based
  BIN-resource extractor (DM5-A method, fixed to record resource names, not
  language IDs).
- Reference pages saved in `/tmp` (ephemeral): `dm5_mac_index.html`,
  `dm5_win_index.html`, `dm5_mac_index_2013.html`, `dm5_win_index_2015.html`,
  `idictate_dm5.html`, `idictate_post.html`, `idictate_howto.html`.

## 7. Follow-ups flagged

1. Deep RE of v1.51 `st1Updata.exe` to confirm the E4 00/E4 03 CDBs, timeouts
   and error mapping are byte-identical to v1.30 (first-pass says the
   mechanism is unchanged, §2).
2. If a DM-5 Mac DMG ever surfaces, extract its firmware .bin and compare
   hashes against the v1.51 `d61c30b2…` value — it would settle whether the
   Mac updater ships the same image and trigger.
3. The v1.51 firmware itself is a same-codebase rebuild (94% shared strings);
   a diff-oriented Ghidra pass could confirm the update engine
   (`DssDecryptFileProc`, `eMMC Boot Start` sequence) is unchanged from
   1.30 — relevant to the Linux updater spec, since 1.51 is the newest
   firmware a Linux updater would most likely ship.
4. DM-2/DM-4: a copy would let the Linux updater spec cover the older
   models, but they are a different model line and were not found; do not
   spend more than a bounded extra search on them.
