# REPORT-DM5-G — Olympus DM5 updater v1.51 vs v1.30: is the trigger identical?

Agent DM5-G, 2026-11-27. Task: confirm or refute, from the decompilation,
whether the v1.51 trigger is identical to v1.30's, so the Linux-updater spec
can state whether it is version-independent.

**Short answer: the device-facing trigger is identical — same E4 00 / E4 03
CDBs, same order, same timeouts, same error mapping. The differences are
host-side only: two sleeps lengthened 2000 → 5000 ms in the single-pass
mode-1 loop, and new host-side drive-selection machinery (a second copy loop
that tries two destinations, and a new vtable slot that orders two recorder
volumes by disk-extent offset). A Linux updater can send the identical
command sequence for both versions; it should use the 5000 ms waits and,
if two OLYMPUS volumes are present, prefer the one with the smaller
StartingOffset (see §7). No version-specific device-protocol branch is
needed. Device-side firmware validation does not differ either — per DM5-C
there is no firmware signature/version/checksum check in the examined code
of either version.**

## 0. Sources and method

- v1.30: `~/workspace/agent-trees/run-DM5-A/extracted/st1Updata.exe`
  (15,486,976 bytes, SHA-256
  `69a67b97f5c5f1acd40eb68b1c91f6c90c797e9cb536df543782ab1457d2827f`).
  Decompilation: DM5-A's `decompiled_calls*.txt` (Ghidra 12.2 project
  `run-DM5-A/ghidra_proj/DM5.gpr`).
- v1.51: `~/workspace/agent-trees/run-DM5-F/downloads/v151_extracted/res148.bin`
  (= st1Updata.exe v1.51, 15,872,000 bytes, SHA-256
  `8d5a24265a1700b8c9da1131895f8ea62986db7a5162411d157a146c9322f2b7`).
  Decompiled in DM5-G's own Ghidra project
  `~/workspace/agent-trees/run-DM5-G/ghidra_proj/DM5G` (program `res148.bin`),
  dumps `decompiled_v151.txt`, `decompiled_v151_stage2.txt`,
  `decompiled_v151_stage3.txt`, `decompiled_v151_stage4.txt` (scripts
  `ghidra_scripts/DumpG*.java`).
- Firmware: v1.30 `st1_firmware.bin` (14,242,828 bytes, SHA-256
  `1a47a53e…410e9`); v1.51 `v151_extracted/st1_extracted/res251.bin`
  (14,619,660 bytes, SHA-256
  `d61c30b2bd1973f9ae43f72286cad16d26bb79fbfaa09bf3d64e9306ebcd640b`).
- Cross-checks done by raw byte scans (CALL targets, dispatcher patterns,
  string extraction) as well as Ghidra decompilation, because Ghidra's
  `getReferencesTo` missed some direct callers (e.g. the mode-1 loops) and
  the decompiler drops arguments on vtable tail calls. Every address below
  was verified in at least one of those two ways.
- Every statement marked **[inference]** is a conclusion drawn from the
  code, not a directly observed fact. Unresolved points are listed in §8.

## 1. The SCSI trigger commands — IDENTICAL

### 1.1 E4 00 (status/query)

| | v1.30 `FUN_0040fc20` | v1.51 `FUN_00410110` |
|---|---|---|
| IOCTL | `0x4d004` (SCSI_PASS_THROUGH) | `0x4d004` |
| Length / CdbLength / SenseInfoLength | `0x2c` / `0xc` / `0x18` | `0x2c` / `0xc` / `0x18` |
| DataIn / DataTransferLength | 1 / `0x100` (256) | 1 / `0x100` (256) |
| TimeOutValue | 2 | 2 |
| DataBufferOffset / SenseInfoOffset | `0x50` / `0x30` | `0x50` / `0x30` |
| CDB | `{E4,00,BE32(p2),BE32(p3),0,p4}` | `{E4,00,BE32(p2),BE32(p3),0,p4}` |
| Retry | up to 10×, Sleep(10) | up to 10×, Sleep(10) |
| Result | first 2 bytes → WORD, byte-swapped | first 2 bytes → WORD, byte-swapped |

Identical, byte for byte.

### 1.2 E4 03 (start update)

| | v1.30 `FUN_0040fff0` | v1.51 `FUN_004104e0` |
|---|---|---|
| IOCTL | `0x4d004` | `0x4d004` |
| Length / CdbLength / SenseInfoLength | `0x2c` / `0xc` / `0x18` | `0x2c` / `0xc` / `0x18` |
| DataIn / DataTransferLength | 2 (UNSPECIFIED) / 0 | 2 (UNSPECIFIED) / 0 |
| TimeOutValue | **300** | **300** |
| DataBufferOffset / SenseInfoOffset | `0x50` / `0x30` | `0x50` / `0x30` |
| CDB | DWORD `0x3e4` = `{E4,03,00,00}`; `Cdb[11] = param_2` | DWORD `0x3e4` = `{E4,03,00,00}`; `Cdb[11] = param_2` |
| Retry | up to 10×, Sleep(10) | up to 10×, Sleep(10) |

Identical. The argument pushed at both trigger sites is 0, so
`Cdb[11] = 0` in both versions (v1.30 push at `0x4116a7`; v1.51 push at
`0x411d77` and at `0x41256e` — see §3).

### 1.3 Wrappers — IDENTICAL

- E4 00 wrapper: v1.30 `FUN_00410d60`, v1.51 `FUN_00411430`. Identical
  logic: set success flag 1; call the E4 00 dispatcher (vtable +0x2c in
  v1.30, +0x30 in v1.51 — the +4 shift, §5); on failure set flag 0 and
  return; if `this+4 == 0` Sleep(1000), else `GetVolumeInformationA` loop
  up to 3× on `X:\` (drive letter from the parameter), breaking on
  `GetLastError` `0x15` (NOT_READY) or `0x57` (INVALID_PARAMETER).
- E4 03 wrapper: v1.30 `FUN_00410e50`, v1.51 `FUN_00411520`. Identical,
  two instructions each: `ADD ECX,0x8; JMP <E4 03 dispatcher>`.

### 1.4 The rest of the SCSI family — IDENTICAL

INQUIRY (`Cdb[0]=0x12`, 0xFF-byte buffer), E0 BE (`{E0,BE,00,0x40}`),
E0 02 (`{E0,02,00,0x12}`, two CStrings out), E0 00 (`{E0,00,00,0x08}`),
E0 12 (`{E0,12,00,0x08}`), E0 01 (`{E0,01,08,00,00,00}`, 8 bytes +
byte-swap) — same CDBs in both binaries (v1.51: `FUN_0040fd80`,
`FUN_0040feb0`, `FUN_00410ea0`, `FUN_00411060`, `FUN_0040ffe0`,
`FUN_00410a60`). E0 00/01/02/12, E4 01/02/04/05/06, E2 02 remain
present-but-uncalled in both (no dispatcher and no direct caller).

## 2. Mode selection, mode-0 path, admin gate — IDENTICAL

- **Mode selection** (`job+4`): v1.51 `FUN_00407520` is the same function
  as v1.30 `FUN_00407180` (the wizard "Next" handler): `*(job+4) == 0` →
  mode-0 orchestrator (`FUN_004066b0` / `FUN_00406450`); `== 1` → mode-1
  orchestrator (`FUN_004069d0` / `FUN_00406770`).
- **Mode-0 orchestrator**: v1.51 `FUN_004066b0` vs v1.30 `FUN_00406450` —
  same structure: manifest extract, mode-0 copy loop, then lock; lock
  returns 0 → construct device-ID object → eject; eject returns nonzero
  → success; otherwise `AfxMessageBox(*(job+0x168), 0x10, 0)`.
- **Lock**: v1.51 `FUN_00403d60` vs v1.30 `FUN_00403db0` — line-for-line
  identical decompilation, including the quirks: `\\.\X:` +
  `CreateFileA(GENERIC_READ|WRITE, share 3, OPEN_EXISTING)`,
  `FSCTL_LOCK_VOLUME` (`0x90018`) retried up to 20× with Sleep(500) (plus
  a stack-passed retry flag and a 6999 ms open-time check),
  `FSCTL_UNLOCK_VOLUME` (`0x9001c`) immediately on success. Return 0 =
  OK, nonzero = failed — same polarity in both.
- **Eject**: v1.51 `FUN_0040ccb0` vs v1.30 `FUN_0040c9b0` — identical:
  `GetDriveTypeA == 2` else return 1 (failure); drive → devnode;
  `dwMajorVersion < 6` → grandparent devnode, else DISK-GUID parent;
  `CM_Request_Device_EjectA(devInst, 0)`; returns 1 on `CR_SUCCESS`, 0
  otherwise. Single caller in both: the mode-0 orchestrator.
- **Admin gate**: v1.51 `FUN_0040f3e0` + ctor `FUN_0040f560` vs v1.30
  `FUN_0040f0c0` + `FUN_0040f240` — identical: `OpenProcessToken`
  (`TOKEN_QUERY`), `GetTokenInformation(TokenGroups)`,
  `AllocateAndInitializeSid` with authority `{0,0,0,0,0,5}`, sub-authorities
  `0x20, 0x220` (SID S-1-5-32-544, BUILTIN\Administrators), `EqualSid`
  over token groups. The `CScsiCommand` ctor still creates the SPTI object
  only if `dwMajorVersion > 4` AND the admin check passes; otherwise
  `CScsiCommand+4` stays 0 and every SCSI dispatcher returns 0.
  (This is DM5-A's admin-gate finding, unchanged in v1.51 — and Robbie's
  correction still stands: he ran it as admin and the trigger still did
  not fire, so the gate alone does not explain the failure. DM5-E is
  tracing that.)
- **Open** (`\\.\X:` + `DM1_API_MUTEX` gate, `CreateMutexA` retry 100 ms
  up to ~10 s): v1.51 `FUN_0040fc50` + `FUN_0040f730` vs v1.30
  `FUN_0040f7a0` + equivalent — same shape.
- **Mode-0 copy loop**: v1.51 `FUN_00413080` vs v1.30 `FUN_00412160` —
  same structure (manifest iteration, per-file path building,
  `CopyFileExA` wrapper `FUN_00412990` / `FUN_00411a70`,
  `GetDriveTypeA` check with error 5/6 mapping, Sleep(2200) at the end,
  no SCSI calls — the eject happens in the orchestrator).

## 3. The mode-1 post-copy trigger sequence — ONE TIMING DIFFERENCE

Single-pass loop, v1.30 `FUN_00411130` vs v1.51 `FUN_00411800`
(verified from the disassembly, not just the decompilation):

| Step | v1.30 `FUN_00411130` | v1.51 `FUN_00411800` |
|---|---|---|
| Sleep after copy loop | 2200 (`PUSH 0x898` @ `0x411606`) | 2200 (`PUSH 0x898` @ `0x411cd6`) |
| `PostMessageA(hwnd, 0x465, 2, 0)`; Sleep(200) | yes | yes |
| Open `\\.\X:` (dispatcher +0x04); fail → error 7 | yes (`FUN_0040ef70`) | yes (`FUN_0040f270`) |
| E4 00 wrapper (all-zero params); fail → error 7 | yes (`FUN_00410d60` @ `0x411685`) | yes (`FUN_00411430` @ `0x411d55`) |
| **Sleep between E4 00 and E4 03** | **2000** (`PUSH 0x7d0` @ `0x41169c`) | **5000** (`PUSH 0x1388` @ `0x411d6c`) |
| E4 03 wrapper (argument pushed = 0); fail → error 8 | yes (`FUN_00410e50` @ `0x4116ab`) | yes (`FUN_00411520` @ `0x411d7b`) |
| **Sleep after E4 03 (before close)** | **2000** (`PUSH 0x7d0` @ `0x4116c0`) | **5000** (`PUSH 0x1388` @ `0x411d90`) |
| Close handle (dispatcher +0x08) | yes (`FUN_0040ef90`) | yes (`FUN_0040f290`) |
| `PostMessageA(hwnd, 0x466, error, 0)` | yes | yes |
| Success: `PostMessageA(hwnd, 0x465, 4, 0)`; Sleep(2000) | yes (`PUSH 0x7d0` @ `0x411720`) | yes (`PUSH 0x7d0` @ `0x411df0`) |

**Difference D1: the two sleeps flanking E4 03 were lengthened from 2000 ms
to 5000 ms in v1.51's single-pass loop.** Everything else in the sequence
— order, CDBs, timeouts, error 7/8 mapping, progress messages — is
identical. The 5000 ms values were confirmed in the raw disassembly
(`PUSH 0x1388` at `0x411d6c` and `0x411d90`); this is not a decompiler
misread.

## 4. NEW in v1.51: a second mode-1 copy+trigger loop

v1.30 has exactly one mode-1 copy loop; v1.51 has two. Proof: a raw
`CALL`-target scan of both binaries shows v1.30's E4 00 wrapper
`FUN_00410d60` has exactly one caller (`0x411685`, inside `FUN_00411130`)
and its E4 03 wrapper `FUN_00410e50` exactly one (`0x4116ab`); v1.51's
E4 00 wrapper `FUN_00411430` has TWO callers (`0x411d55` in
`FUN_00411800`, `0x412546` in `FUN_00411e60`) and its E4 03 wrapper
`FUN_00411520` likewise two (`0x411d7b`, `0x41256e`).

- **v1.51 `FUN_00411e60`** — a second mode-1-style copy loop, called only
  from the mode-1 worker `FUN_00414690` (raw CALL at `0x41487b`; the
  single-pass loop is called from the same worker at `0x4147e2`).
  Differences from `FUN_00411800`:
  - **Two-pass copy**: it copies the manifest files to a first destination
    (`param_5`); if that copy fails AND a second destination (`param_6`)
    is non-empty, it retries the whole copy to the second destination
    (`do { … } while (local_48 < 2)` with a `local_5c` destination
    selector). On copy success it runs the trigger once, on whichever
    destination succeeded.
  - **Trigger timing is the OLD timing**: Sleep(2200),
    `PostMessageA(0x465,2,0)`, Sleep(200), open, E4 00 (fail → error 7),
    **Sleep(2000)**, E4 03 (fail → error 8), **Sleep(2000)**, close,
    `PostMessageA(0x466, error)`, success → `PostMessageA(0x465,4,0)` +
    Sleep(2000).
  - It uses the mode-1 `CopyFileExA` wrapper `FUN_004115a0` and Sleep(200)
    between files, like `FUN_00411800`.
- **Worker selection**: v1.30's worker `FUN_004135e0` always calls the
  single loop (`FUN_00411130`, two cloned strings). v1.51's worker
  `FUN_00414690` branches on a dialog/job field at `+0x9c`:
  `*(param_1+0x9c) == 0` → `FUN_00411e60` (four cloned strings:
  `+0xac, +0xa8, +0xa4, +0xa0`); nonzero → `FUN_00411800` (two cloned
  strings: `+0xa8, +0xa0`). The field is initialised to 0 in the
  constructor-equivalent, so the two-pass loop is the default path.
  **[inference]** the field most plausibly records whether one or two
  target drives were found during discovery; the code that sets it to
  nonzero was not located in the examined functions, so this semantic is
  not proven.
- **Net effect for the spec**: the two-pass loop is a host-side copy
  retry (try destination 1, fall back to destination 2). The device
  still receives exactly one E4 00 → E4 03 sequence on one drive, with
  the same CDBs and the 2000 ms waits. A Linux updater may implement the
  same fallback (try the first recorder volume, then the second) but it
  is not a protocol difference.

## 5. NEW in v1.51: vtable slots +0x10 and +0x54 (drive selection)

The `CScsiCommandSpti` vftable moved from `0x44e084` (v1.30, 20 slots)
to `0x45008c` (v1.51, 22 slots). The pre-vtable DWORD in both points to
an MSVC RTTI Complete Object Locator blob of identical structure, which
is what pins the v1.51 table base (a naive +0x2000 shift of the v1.30
base lands 4 bytes early). Slot mapping (v1.30 → v1.51): every slot
shifts by +0x04 after the insertion point. Dispatcher inventory was
verified by byte-pattern scan of both `.text` sections (four dispatcher
shapes: `JMP [EAX+slot]` with null check, `CALL EDX` + return 1 for
close, `JMP [EAX+slot]` returning `0xFFFF` for iterate, and a
`CMP [ECX+4],0; JZ` variant):

| Dispatcher | v1.30 | v1.51 |
|---|---|---|
| open (+0x04) | `0x40ef70` | `0x40f270` |
| close (+0x08) | `0x40ef90` | `0x40f290` |
| iterate (+0x0c) | `0x40efb0` | `0x40f2b0` |
| **new slot (+0x10)** | — (no such slot) | **`0x40f2d0`** |
| +0x14 / +0x18 (equality predicate `return p1==p2`) | `0x40efd0` | `0x40f2f0` |
| E4 00 (+0x2c / +0x30) | `0x40eff0` | `0x40f310` |
| E4 03 (+0x38 / +0x3c) | `0x40f010` | `0x40f330` |

No dispatcher exists for any other slot in either version, including the
new +0x54 slot (see below).

### 5.1 New slot +0x10 — `FUN_00410d50` (two-drive finder)

- Enumerates `GetLogicalDrives()`, drives C:–Z:, `GetDriveTypeA == 2`
  (removable) only; for each, calls helper `FUN_0040fd30(drive_idx,
  param_1, &value)`.
- Keeps the FIRST TWO matching drives; outputs them ordered so
  `*param_2` is the drive with the LARGER per-drive value and `*param_3`
  the smaller (swaps if needed); outputs `0xffff` for a missing side.
- Reachable via dispatcher `FUN_0040f2d0`, whose sole caller (raw CALL
  scan + Ghidra xrefs agree) is `FUN_00405c50`. That function calls the
  dispatcher, and on success stores the larger-value drive's letter at
  `job+0x1a0` and the smaller-value drive's letter at `job+0x1a4`
  (letters built as `drive_idx + 'A'`), returning 1; returns 0 if no
  drive matched. `FUN_00405c50` itself is called only from `0x4076df`,
  inside a small mode-dispatch function (~`0x407662`) that calls it only
  in the `job+4 == 1` (mode 1) branch.
- So the two drive letters feed the two destinations of the new
  two-pass copy loop (§4). **[inference]**

### 5.2 New slot +0x54 — `FUN_00410b90` (disk extents)

- `DeviceIoControl(handle, 0x560000, NULL, 0, outbuf, 0x20,
  &bytesReturned, NULL)`, retry up to 10× with Sleep(10); returns 1 on
  success, 0 if all retries fail or the handle/`param_2` is NULL.
  `0x560000` = `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS`.
- **The returned value is the low DWORD of the first extent's
  `StartingOffset`** — verified from the disassembly, not the decompile:
  the out buffer is the 0x20-byte stack region starting at
  `[ESP0-0x20]`; the stored DWORD is read from `[ESP0-0x18]` =
  out_buffer+8, and in `VOLUME_DISK_EXTENTS` offset +8 is the low DWORD
  of `Extents[0].StartingOffset` (layout: +0 count, +4 DiskNumber, +8
  StartingOffset low, +12 StartingOffset high, +16 ExtentLength).
- It has NO `CScsiCommand` dispatcher, and no direct CALL to it exists —
  but it is NOT dead code: it is reached through the discovery core
  `FUN_0040faa0` (§6), which calls it via the Spti vtable
  (`(*this + 0x54)`).

### 5.3 Helper `FUN_0040fd30`

- `FUN_0040faa0(drive_idx, param_2, &value)`; returns `0xffff` if that
  returns 0, else returns the drive index and writes the value through
  `*param_3`. Called from the iterate slot and from the new +0x10 slot.

## 6. Discovery core and iterate — same sequence, two v1.51 additions

### 6.1 Per-drive discovery: v1.30 `FUN_0040f630` vs v1.51 `FUN_0040faa0`

Same sequence in both (slot numbers shift +0x04 in v1.51):

1. OPEN the drive (vtable +0x04) — fail → return 0.
2. INQUIRY (v1.30 +0x18 / v1.51 +0x1c) — fail → close, return 0.
3. Vendor check: `Left(vendor, 7)` vs `"OLYMPUS"` (`_mbscoll`) —
   mismatch → return 0.
4. E0 BE (v1.30 +0x1c / v1.51 +0x20) — fail (returns 0) → close, return 0.
5. CLOSE (vtable +0x08).

v1.51 additions (both resolved from the `FUN_0040faa0` disassembly):
- **(a) The E0 BE return value is kept** (v1.30's function is `void` and
  discards it). It becomes the function's return value.
- **(b) The E0 BE response's first DWORD must equal a caller-supplied
  expected value** (the 2nd stack argument, passed down from the
  discovery caller through iterate / the new slot): at `0x40fbc4` the
  code compares that argument with the first DWORD of the E0 BE output
  buffer and fails the drive (returns 0) on mismatch. The concrete
  expected value on the recorder path was not pinned from statics —
  it arrives from whoever calls iterate / the new slot, and that call
  chain was not fully traced. **[open static]**
- **(c) If the E0 BE check passes and the out-pointer argument is
  non-NULL, the new +0x54 extents slot is called** (direct vtable call
  at `0x40fbdd`) and its result (StartingOffset low DWORD, §5.2) is
  stored through the out-pointer. When called via `FUN_0040fd30` the
  out-pointer is always non-NULL, so the extents call executes on that
  path (given steps 1–4 pass).

### 6.2 Iterate slot: CHANGED

- v1.30 `FUN_00410700`: enumerates C:–Z: removable drives and calls a
  **callback** (`(*this + 0x10)(drive_idx, param_2)`), returning on the
  FIRST drive where the callback returns != `0xffff`.
- v1.51 `FUN_00410c90`: enumerates the same way but calls
  `FUN_0040fd30` directly and returns the drive with the **SMALLEST**
  per-drive value (StartingOffset low DWORD), or `0xffff` if none
  matched.

### 6.3 Discovery wrapper: same shape

v1.30 `FUN_0040f860` (slot +0x10) and v1.51 `FUN_0040fd10` (slot +0x14)
are the same two-line wrapper: call the discovery core (`FUN_0040f630` /
`FUN_0040f950`), return the drive index if nonzero else `0xffff`.

### 6.4 Device-change handlers: unchanged

The +0x14/+0x18 equality-predicate dispatcher has exactly 2 callers in
both versions (v1.30: `0x4075bb`, `0x40a89a`; v1.51: `0x406555` in the
wizard device-change handler `FUN_00406460`, `0x40ab9a` in the second
handler `FUN_0040aa90`) — both handlers loop over drive letters on
`DBT_DEVICEREMOVECOMPLETE` and call the dispatcher. Same in both.

## 7. The two new imports — UI plumbing, not trigger

Import diff vs v1.30 st1 (verified with pefile): identical 13-DLL set;
v1.51 adds only `LoadLibraryExA` (KERNEL32) and `SetTimer` (USER32).

- **`SetTimer`** — one caller, `FUN_00406460` (wizard property-sheet
  device-change handler): on `DBT_DEVICEARRIVAL` (0x8000) with a volume
  device (`*(param_3+4) == 2`) it arms a 300 ms debounce timer
  (`SetTimer(hwnd, 2, 300, NULL)`). New in v1.51; touches only device
  arrival handling, not the trigger.
- **`LoadLibraryExA`** — one caller, `FUN_00418eef`, called from
  `FUN_0041917b` (locale initialisation): it builds a
  `<dll>_<locale>` path and loads a localized satellite DLL
  (`GetUserDefaultUILanguage` / `GetSystemDefaultUILanguage`, with
  registry/`ntdll` fallbacks). Standard MFC MUI startup plumbing, not
  trigger-related.

## 8. The "Cannot start to update" gate — present identically, gate untraced

- The string `"Cannot start to update. Once unplug the device, please try
  to update again."` is present as UTF-16 in both binaries, 9 occurrences
  each (localized copies at `0x4cec80`–`0x4cf160` in v1.51), plus the
  single-occurrence driver string `"The firmware update driver has not
  been installed correctly."` and 9 occurrences of `"Complete PJ-10
  firmware transferring"`. DM5-A's paraphrase of the driver string does
  not match the literal text; the literal text above is exact.
- In NEITHER version is the string referenced by a code address — it is
  loaded by string-table ID (hence 9 localized copies and zero xrefs in
  Ghidra). The gating condition therefore cannot be found via string
  xrefs in either version; it must be traced via the error-code flow
  (post-copy error codes 5/6/7/8/9 → `PostMessageA(0x466, code)` → the
  dialog). That tracing is DM5-E's open item. No version difference in
  the string's presence or form was found.

## 9. Firmware-side check comparison (secondary task)

v1.51 firmware `res251.bin` vs v1.30 `st1_firmware.bin` (string
extraction, `strings -a`):

- **Dss check set: IDENTICAL.** 84 Dss-related strings in each; the only
  apparent differences are 4 strings whose first byte differs (`w1…` in
  1.51 vs `q1…` in 1.30 — `DssDecryptFile`, `DssEncodeFile`,
  `DssEncryptFile`, `DssFinalize` "Invalid Param." / "Not Initialized").
  Those are prefix-byte artifacts of crude ASCII extraction (the byte
  immediately before the string in the binary differs because the code
  layout shifted); the strings themselves are identical. All
  `DssDecryptFileProc` checks are present in both: "Invalid header block
  num", "Invalid version id", "Invalid self id", "DssCryptDecrypt
  failed", "Verify failed", "DssCryptInitEncrypt failed", etc.
- **Update-engine strings: IDENTICAL.** Same update path
  `D:/system/update/t2020_firm.bin`, `****** eMMC Boot Start/End ******`,
  `step: emmc_div_data_write()`, `step: f_mkfs()`,
  `<<Step2 update>>`, and the `TrgtCtrlBeginUpdateRequest` mailbox
  strings. Version strings differ as expected (`Ver 1.300` vs
  `Ver 1.510`).
- **Correction to DM5-F's first pass:** `DssFinalize` is NOT new in
  v1.51 — it is present in v1.30 too (with the `q1` prefix byte).
- **Interpretation — DM5-C's correction applies to both versions:**
  the Dss crypto (AES, password-derived key) validates DSS *audio*
  files (`.dss` / `.ds2` / `.enc`), NOT the firmware image. The shipped
  `t2020_firm.bin` is a raw plaintext ARM image; it would fail every DSS
  header check. DM5-C found no signature, version, or checksum check on
  the `.bin` in the examined v1.30 device code, and the identical Dss
  string set plus identical update-engine strings give no reason to
  expect one in v1.51. Caveat (DM5-C §7): a check could still hide in
  the T-Kernel mailbox receiving task (trigger `0x2806c`) or in the
  bootloader at next boot — unexamined in both versions.
- v1.51 firmware is 14,619,660 bytes (+376,832 vs v1.30); 80.3% of bytes
  differ across the common prefix but 94% of strings are shared — same
  codebase rebuilt and re-laid-out (DM5-F). No added or removed
  validation checks were found.

## 10. Verdict — version-independent, with two notes for the spec

**The update mechanism (host trigger + device validation) is the same in
1.51 as in 1.30 for the purposes of a Linux updater. No
version-specific protocol branch is needed.** The evidence:

1. **Trigger bytes identical**: E4 00 then E4 03, same CDBs, same
   IOCTL, same timeouts (2 s / 300 s), same order, same error 7/8
   mapping, same progress messages. A Linux updater can send the
   identical sequence for a v1.30 or a v1.51 recorder.
2. **Timing note (the one behavioural difference)**: v1.51's single-pass
   loop waits **5000 ms** (not 2000 ms) between E4 00 → E4 03 and after
   E4 03. The two-pass loop keeps 2000 ms. **Recommendation: a Linux
   updater should use the 5000 ms waits unconditionally** — extra settle
   time is harmless for a v1.30 device and matches v1.51's behaviour.
   (The waits are host-side sleeps, not device timeouts; the device
   cannot distinguish them except by timing.)
3. **Drive selection (host-side only)**: v1.51 adds machinery to find
   and order TWO recorder volumes (new slots +0x10/+0x54, two-pass copy
   loop, StartingOffset ordering). The device still gets one E4 00 →
   E4 03 on one drive. For a Linux updater: enumerate removable volumes
   whose INQUIRY vendor is `OLYMPUS` and whose E0 BE check passes; if
   more than one is present, prefer the one with the **smaller**
   `StartingOffset` from `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS`
   (equivalently `SG_IO`-adjacent `BLKGETSIZE`/sysfs extent data on
   Linux) — that matches the updater's own iterate choice — and, if the
   copy to it fails, fall back to the other volume, mirroring the
   two-pass loop. **[inference]** for the fallback recommendation; the
   iterate's smallest-offset choice is directly observed.
4. **Device-side validation: no branch needed.** Per DM5-C (both
   versions' string sets identical, §9), the device does not
   signature-check, version-check, or checksum the `.bin` in the
   examined code — it copies the raw image to
   `D:/system/update/t2020_firm.bin` and programs it. Ship the correct
   version's `.bin` (v1.51's is the newest, and the one a Linux updater
   would most likely ship); no per-version validation step has to be
   replicated.
5. **Mode 0 (eject path) is unchanged** (§2): same lock/eject sequence,
   same polarities. A Linux updater's eject equivalent (`sg_start
   --stop` / `eject` / `udisksctl power-off` after unmount) needs no
   version branch either.
6. **The host-side failure Robbie observed** (admin, trigger still did
   not fire, "Cannot start to update") is NOT explained by any v1.51
   difference found here — the admin gate, the trigger CDBs, and the
   error string are identical in both versions. That failure remains
   DM5-E's open investigation; nothing in v1.51 changes its scope.

## 11. Open points (not blocking the verdict)

1. The concrete expected value compared against the E0 BE response's
   first DWORD in `FUN_0040faa0` (§6.1b) was not pinned from statics —
   it is passed down from the discovery caller. A live USB trace
   (DM5-B §9, still awaiting Robbie's authorisation and the physical
   recorder) would show the E0 BE response and settle it.
2. The setter of the worker's `+0x9c` field (§4) was not located; its
   semantic (one vs two target drives) is inference.
3. The "Cannot start to update" gating condition is DM5-E's item.
4. st2 (v1.51: 42,344,448 bytes, 283 files) was not reverse-engineered;
   the trigger comparison covers st1 only, which is where the trigger
   lives in v1.30. DM5-F notes st2's growth is mostly new alarm WAVs and
   updated Nuance ASR models.
5. Which PID (`0x0240` / `0x0241`) is mass-storage mode remains open
   (DM5-B).

## 12. Address map (v1.30 → v1.51)

| Function | v1.30 | v1.51 |
|---|---|---|
| E4 00 command | `FUN_0040fc20` | `FUN_00410110` |
| E4 03 command | `FUN_0040fff0` | `FUN_004104e0` |
| E4 00 wrapper | `FUN_00410d60` | `FUN_00411430` |
| E4 03 wrapper | `FUN_00410e50` | `FUN_00411520` |
| E4 00 dispatcher | `FUN_0040eff0` (+0x2c) | `FUN_0040f310` (+0x30) |
| E4 03 dispatcher | `FUN_0040f010` (+0x38) | `FUN_0040f330` (+0x3c) |
| open / close dispatchers | `0x40ef70` / `0x40ef90` | `0x40f270` / `0x40f290` |
| iterate dispatcher | `0x40efb0` | `0x40f2b0` |
| iterate slot | `FUN_00410700` | `FUN_00410c90` |
| discovery wrapper slot | `FUN_0040f860` (+0x10) | `FUN_0040fd10` (+0x14) |
| discovery core | `FUN_0040f630` | `FUN_0040faa0` |
| per-drive helper | — | `FUN_0040fd30` |
| new two-drive slot | — | `FUN_00410d50` (+0x10), dispatcher `0x40f2d0` |
| new extents slot | — | `FUN_00410b90` (+0x54), no dispatcher |
| two-drive store | — | `FUN_00405c50` |
| mode-1 single-pass loop | `FUN_00411130` | `FUN_00411800` |
| mode-1 two-pass loop | — | `FUN_00411e60` |
| mode-1 worker | `FUN_004135e0` | `FUN_00414690` |
| mode-0 loop | `FUN_00412160` | `FUN_00413080` |
| mode-0 orchestrator | `FUN_00406450` | `FUN_004066b0` |
| mode-1 orchestrator | `FUN_00406770` | `FUN_004069d0` |
| "Next" handler (mode select) | `FUN_00407180` | `FUN_00407520` |
| lock | `FUN_00403db0` | `FUN_00403d60` |
| eject | `FUN_0040c9b0` | `FUN_0040ccb0` |
| admin check / SPTI ctor | `FUN_0040f0c0` / `FUN_0040f240` | `FUN_0040f3e0` / `FUN_0040f560` |
| CScsiCommandSpti vftable | `0x44e084` (20 slots) | `0x45008c` (22 slots) |
| SetTimer caller | — | `FUN_00406460` |
| LoadLibraryExA caller | — | `FUN_00418eef` (via `FUN_0041917b`) |
