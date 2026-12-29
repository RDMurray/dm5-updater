# REPORT-DM5-E — Olympus DM5 firmware updater: specification of the update mechanism

**Agent DM5-E, 2026-11-26. Status: FINAL.**

## What this report is

Robbie does **not** need the Windows updater fixed. He needs a precise
**specification of the update mechanism** so he can write a Linux updater.
This report is that spec input: what the Windows updater (`st1Updata.exe`)
checks, in what order, with what exact parameters, before and while sending
the trigger commands — and what each check's failure means.

The lead finding (§1) is the trace of the exact error Robbie sees on recent
Windows even when run as administrator:

> **st1Updata — "Cannot start to update. Once unplug the device, please try to update again."**

Whatever gates that message is a precondition a Linux updater must satisfy.
It is traced here to the exact check, with the full call chain.

All addresses are virtual addresses in `st1Updata.exe` (image base
`0x400000`, PE32 GUI). Function names are Ghidra's `FUN_004xxxxx` labels.
String IDs are from the string-table resource 206. Inferences are labelled
**[inference]**; everything else is read directly from disassembly or
decompilation. Prior reports: [REPORT-DM5-A.md](sandbox://workspace/agent-trees/REPORT-DM5-A.md)
(host-side trigger paths, CDBs) and [REPORT-DM5-B.md](sandbox://workspace/agent-trees/REPORT-DM5-B.md)
(device-side firmware, update engine).

---

## 1. Lead finding — the "Cannot start to update" message, traced

### 1.1 The message and where it lives

* String ID **13016** in string-table resource 206 (69,100 bytes, UTF-16LE):
  `Cannot start to update. \nOnce unplug the device, please try to update again.`
  (ENU column; the JPN column is the real translation, the other languages
  repeat the English. The ENU table is incomplete in places — see §2.7.)
* The string is loaded into **two** objects at startup, but displayed from
  only one place (proved by exhaustive enumeration of every `AfxMessageBox`
  call in the binary — 11 sites, §1.4).

### 1.2 The only display site

The progress dialog `CUpdateProgress` (dialog template 106, `0x6a`,
vftable `0x44e2cc`) receives the updater's internal error reports as
window messages. Its message map (`.rdata`) contains:

| Message | Handler | At |
|---|---|---|
| `0x465` (progress) | `FUN_00413170` | `0x44e458` |
| `0x466` (error) | `FUN_00413210` | `0x44e470` |

`FUN_00413210` (`0x466` handler) maps the error code (`wParam`) to a
message string held in the dialog object, then shows it:

```c
switch (wParam) {           // error code
  case 5: msg = dialog+0x90; break;
  case 6: msg = dialog+0x84; break;
  case 7: msg = dialog+0x88; break;
  case 8: msg = dialog+0x8c; break;
  case 9: FormatMessage-style (string 401, lParam = code); break;
  default: msg = "";
}
if (msg != "") AfxMessageBox(msg, MB_ICONERROR /* 0x10 */, 0);
CWnd::UpdateData(dialog, 0);
```

`AfxMessageBox` uses the application name as the caption — hence the
`st1Updata` title Robbie sees. The dialog's four error strings are
installed by `FUN_00412f90` (called from the mode-1 orchestrator
`FUN_00406770`), which copies them from the wizard sheet's loaded strings:

```c
FUN_00412f90(dialog, sheet+0x164, sheet+0x15c, sheet+0x160, sheet+0x150);
//  dialog+0x84 = arg2, dialog+0x88 = arg3, dialog+0x8c = arg4, dialog+0x90 = arg5
```

The sheet's strings are loaded by `FUN_00405300` (string IDs → fields):
`+0x150` = 13002, `+0x15c` = **13016**, `+0x160` = 13017, `+0x164` = 13018.
The argument order was verified from the disassembly of `FUN_00406770`
(the four `CloneData` calls push in order `+0x150, +0x160, +0x15c,
+0x164`; `__thiscall`/`stdcall` right-to-left order makes the last push
the first parameter), and the resulting mapping is semantically coherent
on all four codes. The full error-code table is therefore:

| `0x466` wParam | Dialog field | String ID | Text (ENU) |
|---|---|---|---|
| 5 | `+0x90` | 13002 | "The device has been disconnected." |
| 6 | `+0x84` | 13018 | "No disk space.\nPlease delete some files and try again." |
| **7** | **`+0x88`** | **13016** | **"Cannot start to update. \nOnce unplug the device, please try to update again."** |
| 8 | `+0x8c` | 13017 | "Update failed." |
| 9 | — | 401 (formatted) | manifest-extraction error + hex code |

**So Robbie's message is mode-1 error 7, and nothing else can display it.**

### 1.3 What sets error 7 — the exact condition

Error 7 is posted only by the mode-1 copy/trigger worker
`FUN_00411130`, in its post-copy tail (disassembly `0x411602` onward).
The sequence after a successful copy, verbatim from the code:

```
Sleep(2200);                                  // 0x898 ms
if (copy OK) {
    driveLetter = destDir[0] - 'A';           // destination drive letter index
    if (hwnd) { PostMessageA(hwnd, 0x465, 2, 0); Sleep(200); }   // "trigger phase"
    // Step 1 — Open
    if (FUN_0040ef70(wrapper+8, driveLetter) == 0) { error = 7; goto report; }
    // Step 2 — E4 00 + wait-for-volume-gone
    if (FUN_00410d60(wrapper, driveLetter, 0, 0, 0, &respWord, &okFlag) == 0)
        { error = 7; goto report; }
    Sleep(2000);
    // Step 3 — E4 03
    if (FUN_00410e50(wrapper, 0) == 0) { error = 8; }
    Sleep(2000);
    FUN_0040ef90(wrapper+8);                  // Close
    if (result != 0) goto success;
report:
    if (hwnd) PostMessageA(hwnd, 0x466, error, 0);   // <-- displays 13016 for error 7
success:
    if (hwnd && okFlag && param_5 && result) { PostMessageA(hwnd, 0x465, 4, 0); Sleep(2000); }
}
```

Error 7 therefore means **exactly one of** (in order tested):

1. **`FUN_0040ef70` returned 0 — the Open step failed.** That function
   tail-calls vftable slot `+0x04` (`FUN_0040f7a0`), which (a) acquires the
   system-wide named mutex **`DM1_API_MUTEX`** via `FUN_0040f410`
   (`CreateMutexA`, retry every 100 ms for up to 10,000 ms if it already
   exists — `ERROR_ALREADY_EXISTS 0xB7`), then (b) opens the device path
   `\\.\X:` (`CreateFileA`, `GENERIC_READ|GENERIC_WRITE`, share
   read+write, `OPEN_EXISTING`). It returns **1 if the mutex was acquired,
   even if `CreateFileA` failed** (handle left 0); 0 only on mutex timeout.
   So this branch is, in practice, a mutex-acquisition failure.
2. **`FUN_00410d60` returned 0 — the E4 00 step failed.** That function
   does two things:
   - Sends **E4 00** via `FUN_0040eff0` → vftable slot `+0x2C`
     (`FUN_0040fc20`). Returns 0 if the SPTI object is NULL (see §4) or if
     the E4 00 command itself fails (see §2.5 for the exact success
     condition: `DeviceIoControl` must succeed **and** `ScsiStatus` must
     be 0, within 10 retries).
   - Then polls **`GetVolumeInformationA("X:\\")` up to 3 times,
     back-to-back with no sleep**, and returns 1 only if the call fails
     with `ERROR_NOT_READY (0x15)` or `ERROR_INVALID_PARAMETER (0x57)` —
     i.e. **the updater requires the volume to become unqueryable
     immediately after E4 00**. If the volume is still queryable after 3
     polls, it returns 0 → error 7 → 13016. (If the SPTI object is NULL
     it sleeps 1,000 ms and returns 1 — unreachable in practice because
     E4 00 already returned 0 in that case.)

### 1.4 Why this is the only site (exhaustiveness check)

All 11 `AfxMessageBox` call sites in `st1Updata.exe`, with what each shows:

| Site | Shows |
|---|---|
| `FUN_0040d790` | formatted string 401 (INI resource-204 extraction errors) |
| `FUN_0040d8f0` | formatted string 401 (resource extraction errors) |
| `FUN_0040e9a0` ×2 | formatted string 401 (manifest extraction errors 0x10002/0x20002/0x40002/0x80002) |
| `FUN_00412160` ×2 | copy-context strings `+0x1c`/`+0x28` (mode-0 copy failures only; not reached when the copy succeeds) |
| `FUN_00406450` | sheet `+0x168` = 13015 "Device is busy." (mode-0 lock/eject failure) |
| `FUN_0040a920` ×2 | sheet-B `+0x150` = 13001 (no admin authority), `+0x15c` = 13006 (OS incompatible) — wizard startup only |
| `FUN_00407c70` ×2 | sheet-A `+0x14c` = 13001 (no admin authority), `+0x158` = 13006 (OS incompatible) — wizard startup only |
| `FUN_00413210` | dialog error strings per §1.2 — **the only site that can show 13016** |

String 13016 is loaded into both sheet objects (`FUN_00405300` →
`+0x15c`; `FUN_00408ab0` → `+0x160`) but no code path displays those
fields directly; the only copy that reaches a message box is the one
`FUN_00412f90` installs as the dialog's error-7 string.

### 1.5 What this means for Robbie's failure

* Robbie's message proves he was on the **mode-1 (SCSI) path**
  (`job+4 == 1` — see §2.1), the copy succeeded, and the failure is in
  the **E4 00 step** (Open/E4 00/volume-gone check), **not** in E4 03
  (that would be error 8, "Update failed.") and **not** in the copy.
* Ranked sub-causes for error 7 on recent Windows (see §4 for the
  background on the admin gate, which is **not** the cause here — Robbie
  ran elevated and the gate passes for an elevated admin):
  1. **E4 00 rejected or unanswered** — `DeviceIoControl
     (IOCTL_SCSI_PASS_THROUGH)` fails 10×, or returns with
     `ScsiStatus != 0`. E.g. the volume handle cannot be used for SCSI
     passthrough under the modern storage driver, or the device is in a
     different mode/PID than the updater expects. **This is the most
     likely cause and the one a USB trace discriminates**: a trace shows
     whether E4 00 is even issued and what status comes back.
  2. **E4 00 succeeds but the volume stays queryable** — the device
     does not drop its volume immediately after E4 00 on this setup, so
     the 3 rapid `GetVolumeInformationA` polls all succeed and the
     updater concludes the update never started. **[inference]** this
     is the most Windows-version-sensitive branch: it depends on how
     fast the volume disappears after E4 00, which is a device +
     enumeration-timing behaviour, not a permission.
  3. **Open/mutex failure** — `DM1_API_MUTEX` held by another updater
     instance for > 10 s. Least likely for a single run.
* **Precondition for the Linux updater (the point of this trace):** after
  sending E4 00, the device must be observed to leave mass-storage mode
  (volume unqueryable / device gone from the bus) before E4 03 is sent.
  If a Linux implementation sends E4 00 and the volume stays, it is in
  exactly the state the Windows updater reports as "Cannot start to
  update" — and it should treat that as "update did not start", not
  proceed to E4 03. Conversely, a Linux updater does not need to
  replicate the 3-poll-no-sleep quirk; it should poll with a sane timeout
  and record what the device actually does.
* Open question for Robbie: **which Windows version** — do not assume;
  the `GetVersionExA` behaviour and the storage stack both vary by
  version, and the volume-disappearance timing (cause 2 above) is the
  branch most likely to differ between versions.

---

## 2. The update mechanism, as a specification

### 2.1 Two modes, selected by a per-job flag

The wizard holds a list of "jobs" (one per detected recorder). Each job has
a mode flag at `job+4` and an expected product ID at `job+8`
(`FUN_00403a90` returns the first job; `FUN_00408980` is a second accessor
on another object). The wizard "Next" handler (`FUN_00407180`) and the
device-detection routine (`FUN_004072a0`) read `job+4`:

| `job+4` | Path | Orchestrator | Detection | Trigger |
|---|---|---|---|---|
| 0 | mode 0 (synchronous) | `FUN_00406450` | USB-hub drive scan `FUN_00406d50` | volume lock + safe-removal eject (§2.6) |
| 1 | mode 1 (progress dialog) | `FUN_00406770` → worker `FUN_00411130` | SCSI iterate `FUN_00405120` | SCSI E4 00 then E4 03 (§2.5) |

**The setter of `job+4` was not found** in `st1Updata.exe` (no immediates
and no setter xref; DM5-A §6 open question, still open). A Linux
implementation therefore cannot copy the selection logic; it must choose
from its own detection (§3.1). Both paths are specified fully below.

Detection, mode 1 (`FUN_00405120` + `FUN_0040f630`): iterate drives;
`INQUIRY` the device; vendor string must be `"OLYMPUS"` (8 bytes,
space-padded); then send `E0 BE 00 40` (per DM5-A). Detection, mode 0
(`FUN_00406d50`): iterate drives `B:`–`Z:`; `GetDriveTypeA` must be 2
(REMOVABLE) or 3 (FIXED); VID must be `0x07B4` (Olympus) and PID must
equal `job+8` (the expected PID — 0x0240 vs 0x0241 question, §5).

### 2.2 Preconditions, in order (wizard startup → copy)

1. **OS version gate** — `FUN_004034a0` returns true iff
   `dwMajorVersion > 4` (from `GetVersionExA` into an `OSVERSIONINFOA`
   embedded in the app object at `+0xa4`). False → message 13006 ("The
   application cannot be opened due to incompatibility with this operating
   system.") and the wizard stops. With no compatibility manifest,
   `GetVersionExA` returns 6.2 on Windows 10/11, so this gate passes
   there. An OS-generation WORD (`+0x190` sheet-B / `+0x1b8` sheet-A) is
   also derived: 4.x→0/1 (Me→1), 5.0→2, 5.1→3, 5.2→4, >5→5.
2. **Single-instance / startup pre-checks** — `FUN_0040e260` gates the
   sheet init on `FUN_0040df90`, `FUN_0040d790` (extracts BIN resource
   204, `FwUpDate.ini`, to a file) and `FUN_0040d8f0`; if the chain
   returns 0 the wizard body is skipped. (`FUN_0040df90`'s exact role
   was not decompiled; it is called first in the chain.)
3. **DSSCancel (AutoPlay suppression)** — when the OS word is > 2,
   `LoadLibraryA("DSSCancel.dll")` + `GetProcAddress("StartAutoPlayCancel2")`
   and call it. This stops Windows AutoPlay from interfering while the
   recorder is connected. (Linux equivalent: inhibit automount/udisks
   during the update — §3.)
4. **Admin check** — `FUN_00401060` (wizard) / `FUN_0040f0c0` (SCSI
   layer): opens the process token (`TOKEN_QUERY`), reads `TokenGroups`,
   builds SID `S-1-5-32-544` (BUILTIN\Administrators) and `EqualSid`s
   every group. **Presence-only: it does not check the
   `SE_GROUP_ENABLED` attribute**, so it passes for an elevated admin
   and for a non-elevated admin (UAC-filtered token still contains the
   SID); it fails only for a non-admin user. On Windows Me (major 4,
   minor 90) it returns true trivially. Failure → message 13001 ("The
   application has been opened by a user without administrator
   authority."). See §4 for why this does not explain Robbie's failure.
5. **SCSI object creation** — `FUN_0040f240` (`CScsiCommand` ctor)
   creates the `CScsiCommandSpti` object (vftable `0x44e084`) only if OS
   major > 4 **and** the admin check passes. If it is not created, every
   SCSI dispatcher silently no-ops (the object pointer at `+4` is NULL
   and each wrapper returns 0). This is the DM5-A "admin gate" — kept
   here as context, not as Robbie's cause.
6. **Manifest extraction** — `FUN_0040e9a0` extracts BIN resource 250
   (the manifest, 240 lines in st2 / 1 line in st1) via `FUN_0040e660`,
   verifies each listed resource's size against the manifest (mismatch
   → flag `0x10002`), and writes each file to the temp directory
   (`CreateFileA` + `WriteFile`). Any failure sets flags `0x10002` /
   `0x20002` / `0x40002` / `0x80002` → error 9 (formatted string 401).
   The manifest's first line for st1 is `251 14242828 t2020_firm.bin`.
   The firmware is BIN resource 251.
7. **Free-space check** — `FUN_00410fc0` (mode 1) / `FUN_004118d0`
   (mode 0): sums the manifest file sizes and calls
   `GetDiskFreeSpaceExA` on the destination drive; insufficient space →
   copy aborts (mode 1: error 6 → 13018 "No disk space."; mode 0: the
   copy loop shows its stored message).

### 2.3 The copy phase (both modes)

* Destination: `<drive>:\System\Update\` (literal `"\\System\\Update\\"`
  at `0x44dc2c`; the firmware lands as `t2020_firm.bin` there — device
  side the path is `D:/system/update/t2020_firm.bin`, DM5-B).
* Files: st1 copies the single firmware file (14,242,828 bytes). st2
  copies ~240 content files (alarm sounds, ASR models, OMF files) per
  its manifest. Copy is `CopyFileExA`, with `Sleep(200)` between files
  (DM5-A). The file list comes from the extracted manifest, in manifest
  order.
* Mode 1 reports progress by posting `0x465` wParam 1 at copy start;
  mode 0 runs the copy synchronously in `FUN_00412160`.
* Copy failure, mode 1: `GetDriveTypeA` of the destination — 0 (UNKNOWN)
  or 1 (NO_ROOT_DIR) → error 5 (13002 "device disconnected"), else
  error 6 (13018 "No disk space."). Copy failure, mode 0: the copy loop
  shows its stored error strings and aborts.

### 2.4 The progress/error protocol (mode 1)

The worker posts to the progress dialog (`CUpdateProgress`); the dialog's
handlers are `FUN_00413170` (`0x465`) and `FUN_00413210` (`0x466`).

`0x465` (progress), `wParam`:
| wParam | Dialog status text (`+0x108`) | Also |
|---|---|---|
| 1 | `+0x78` = string 12004 — ENU blank, JPN "Transferring the firmware." | copy starting |
| 2 | `+0x7c` = string 12002 "Updating the firmware." (JPN adds "Do not remove the USB cable.") | trigger phase; calls progress-bar start |
| 4 | `+0x80` = "" | done; progress set to 100 (`FUN_00412ce0`: `PBM_SETPOS 0x402` + `"%d%%"` label at `+0x104`) |

`0x466` (error), `wParam` = error code 5–9 per §1.2. `lParam` is only
used for code 9 (the manifest-extraction flag). The dialog shows the
mapped message with `AfxMessageBox(..., MB_ICONERROR)` and then calls
`UpdateData`.

### 2.5 The mode-1 trigger sequence (exact bytes and parameters)

Runs in `FUN_00411130` after the copy, on the handle opened by slot
`+0x04`. All SCSI traffic goes through `IOCTL_SCSI_PASS_THROUGH`
(`0x4D004`) on a handle to `\\.\X:` (see §2.5.1). The `SCSI_PASS_THROUGH`
structure is 44 bytes (`Length = 0x2c`), `CdbLength = 12`,
`SenseInfoLength = 24` (`0x18`), `DataBufferOffset = 80` (`0x50`),
`SenseInfoOffset = 48` (`0x30`).

#### 2.5.1 Open (vftable slot `+0x04`, `FUN_0040f7a0`)

1. Acquire mutex **`DM1_API_MUTEX`** (`FUN_0040f410`): `CreateMutexA(NULL,
   FALSE, "DM1_API_MUTEX")`; if it already exists (`ERROR_ALREADY_EXISTS
   0xB7`), close the handle and retry after `Sleep(100)`, up to 10,000 ms
   total. Returns 1 on success, 0 on timeout.
2. Build the path from the template at `0x44e074` (`\\.\?:`, `?` replaced
   by the destination drive letter): **`\\.\X:`**.
3. `CreateFileA(path, GENERIC_READ|GENERIC_WRITE (0xC0000000), share
   read+write (3), OPEN_EXISTING (3), 0)`. Store the handle at `this+0xc`.
4. Returns 1 if the mutex was acquired (even if `CreateFileA` failed,
   leaving handle 0); 0 only on mutex timeout.

#### 2.5.2 E4 00 — status/query (vftable slot `+0x2C`, `FUN_0040fc20`)

* Precondition: handle at `this+0xc` nonzero, else returns 0 immediately.
* `SCSI_PASS_THROUGH`: `DataIn = 1` (`SCSI_IOCTL_DATA_IN`),
  `DataTransferLength = 256` (`0x100`), `TimeOutValue = 2` (seconds).
* CDB (12 bytes), all zero after the opcode — the three parameter
  DWORDs/byte passed in are 0, and `FUN_0040f500` byte-swaps each
  parameter DWORD into the CDB (big-endian per SCSI convention; moot
  here since all are zero):
  `E4 00 00 00 00 00 00 00 00 00 00 00`
* `DeviceIoControl(handle, 0x4D004, in = SPT 44 B, out = SPT 336 B
  (44 + 256 data + 48 sense region), ...)`. Retry up to **10 times**
  with `Sleep(10)` between attempts while `DeviceIoControl` returns 0.
* **Success condition: `DeviceIoControl` returns nonzero AND
  `ScsiStatus == 0` (GOOD).** Otherwise the function returns 0.
* On success, the first WORD of the 256-byte data buffer is byte-swapped
  (`FUN_0040f530`, device big-endian → host order) into the caller's
  out-parameter. Its semantics are not decoded by the updater beyond
  that copy (DM5-B: device-side E4 00 semantics remain inference —
  "status/query", 256-byte payload layout unknown; a live USB trace is
  the way to pin it down).
* The caller (`FUN_00410d60`) then requires the volume to become
  unqueryable (§1.3 step 2): `GetVolumeInformationA("X:\\")` failing
  with `0x15`/`0x57` within 3 back-to-back polls, else error 7.

#### 2.5.3 E4 03 — start update (vftable slot `+0x38`, `FUN_0040fff0`)

* Sent `Sleep(2000)` after the E4 00 step, on the same handle.
* Precondition: handle nonzero, else returns 0.
* `SCSI_PASS_THROUGH`: `DataIn = 2` (`SCSI_IOCTL_DATA_UNSPECIFIED`),
  `DataTransferLength = 0`, `TimeOutValue = 300` (`0x12c` seconds).
* CDB (12 bytes): **`E4 03 00 00 00 00 00 00 00 00 00 00`** — `Cdb[11]`
  is the single byte parameter passed in, which the caller sets to 0.
* `DeviceIoControl(handle, 0x4D004, in = SPT 44 B, out = SPT 80 B, ...)`.
  Retry up to **10 times** with `Sleep(10)` between attempts.
* **Success condition: `DeviceIoControl` returns nonzero AND
  `ScsiStatus == 0`.** Returns that BOOL (0 on failure → error 8,
  "Update failed.").
* After E4 03: `Sleep(2000)`, then Close (slot `+0x08`,
  `FUN_0040f840`, closes the handle; `FUN_0040ef90` returns 1 if the
  object existed). On success the dialog is posted `0x465` wParam 4.

#### 2.5.4 Timing summary (mode 1, post-copy)

`Sleep(2200)` → `0x465/2` → Open → E4 00 (+ volume-gone poll) →
`Sleep(2000)` → E4 03 → `Sleep(2000)` → Close → `0x466/error` or
`0x465/4`. Total minimum ~6.4 s plus the E4 03 execution time (the
device then repartitions and reflashes; DM5-B's update engine takes far
longer on the device side, and the 300 s E4 03 timeout covers it).

### 2.6 The mode-0 trigger sequence (volume lock + eject)

Runs in `FUN_00406450` after the copy (`FUN_00412160`):

1. **Lock/flush** — `FUN_00403db0`: `CreateFileA("\\.\X:",
   GENERIC_READ|GENERIC_WRITE, share 3, OPEN_EXISTING)`; then
   `DeviceIoControl(handle, FSCTL_LOCK_VOLUME (0x90018))`, retrying up
   to **20 times** with `Sleep(500)` between attempts; on success it
   immediately issues `DeviceIoControl(handle, FSCTL_UNLOCK_VOLUME
   (0x9001c))` — so this is a **flush**, not a held lock. Returns 0 on
   success (lock acquired at least once), nonzero on failure. Failure
   (or `CreateFileA` failing) → error path below.
2. **Eject** — `FUN_0040c9b0`: resolves the parent devnode (via the
   mode-0 discovery chain `FUN_0040c510`: drive → devnode via VOLUME
   GUID, `CM_DRP_DRIVER` key match against the hub-port driver key) and
   calls **`CM_Request_Device_EjectA(parentDevnode, 0)`**. Returns
   nonzero on success.
3. Failure of either step → `AfxMessageBox` sheet `+0x168` = **13015
   "Device is busy.\nYou cannot update firmware during device busy."**
   (MB_ICONERROR). Success → the wizard proceeds; the UI string for this
   path is "When you unplug USB cable, automatically PJ-10 start to
   upgrade firmware."

### 2.7 String-table notes (for the reimplementation's messages)

* Resource 206 is a TSV (UTF-16LE) with columns
  `WinVal JPN ENU FRA ESP DEU ITA RUS CHT CHS KOR`, 59 rows. The **JPN
  column is the authoritative text**; the ENU column is incomplete:
  string 12004 is blank in ENU (JPN "Transferring the firmware.") and
  12002's ENU drops the JPN's second sentence ("Do not remove the USB
  cable."). Quote the JPN intent where the ENU is blank.
* Neighbouring IDs a Linux updater will want: 13001 (no admin), 13002
  (disconnected), 13005 (DSS Player running), 13006 (OS incompatible),
  13008 ("Install the driver to update the firmware."), 13009 (restart
  required), 13012 ("The firmware update driver has not been installed
  correctly."), 13013 (file in use), 13015 (device busy), 13016, 13017,
  13018, 12005 ("The firmware has been successfully updated to version
  %s."). 13008/13012 refer to a "firmware update driver" — no driver
  install/load call for such a driver was found in the trigger paths
  (see §4.3); treat as legacy text.

### 2.8 Things that look like triggers but are not

* **`FUN_00403900` (the `AfxBeginThread` worker in mode 1)** is not the
  update thread. It is a WinMe/Win2k-era HOTPLUG workaround: only when
  the OS-generation WORD is 1 (Me) or 2 (2k) it loads `HOTPLUG.DLL`,
  creates a dialog from resource `#330`, reads its title (fallback
  `"OlympusDummy"`), and waits up to 10 s for a flag set by
  `FUN_00403530`. On modern Windows (OS word 5) it returns immediately
  and does nothing. A Linux updater must not replicate it.
* **`TrgtCtrlBeginUpdateRequest` / `EnableUpdate` / `EndUpdateRequest`**
  in the firmware are **display-control** functions (DM5-B correction),
  not firmware-update functions. Do not use those names for the update
  path.
* **E0 00/01/02/12, E4 01/02/04/05/06, E2 02** are dead code in the
  host updater (DM5-A dispatcher scan). Only INQUIRY, E0 BE, E4 00 and
  E4 03 are ever sent.

---

## 3. What a Linux reimplementation must do differently

This section separates **device requirements** (the recorder itself
demands them — keep them) from **Windows-specific machinery** (replace
with the Linux equivalent).

### 3.1 Device requirements (keep)

| Requirement | Source |
|---|---|
| Copy `t2020_firm.bin` (14,242,828 B, st1) to `\System\Update\` on the recorder's mass-storage volume before any trigger | §2.3, DM5-A |
| Send E4 00 (12-byte CDB, all zero after opcode; data-in 256 B; 2 s timeout; success = transport OK + `ScsiStatus == 0`) and read the 256-byte response (first WORD is copied out by the updater; layout unknown — trace it) | §2.5.2 |
| After E4 00, the device must leave mass-storage mode (volume unqueryable / device gone) — the updater treats "still queryable" as "update did not start" | §1.3 |
| Send E4 03 (12-byte CDB `E4 03 00…`, `Cdb[11] = 0`; no data; 300 s timeout; success = transport OK + `ScsiStatus == 0`) | §2.5.3 |
| Order: copy → E4 00 → (volume gone) → wait 2 s → E4 03 → wait 2 s → close | §2.5.4 |
| The firmware image must be byte-identical: the device decrypts and verifies it (`DssDecryptFileProc`) before writing (DM5-B). No modified/re-signed image will pass. Version identity is a separate question for DM5-C. | DM5-B |

### 3.2 Windows-specific machinery (replace)

| Windows piece | Linux equivalent / note |
|---|---|
| `IOCTL_SCSI_PASS_THROUGH` (`0x4D004`) on a `\\.\X:` handle | `SG_IO` (`ioctl(fd, SG_IO, &sg_io_hdr)`) on the `/dev/sgN` node for the recorder, or `sg_raw -s 256 -t 2 E4 00 00 …` / `sg_raw -t 300 E4 03 …` for a manual test. CDB bytes, timeouts and the `ScsiStatus == 0` success rule carry over verbatim. |
| `CreateFileA("\\\\.\\X:", GENERIC_READ\|GENERIC_WRITE)` | Open the sg node read/write. Note the updater opens the *volume*, not the physical drive — on Linux, find the sg node via the block device (`/sys/block/sdX/device/scsi_generic/sgN`) or by scanning `sg_scan` for VID `0x07B4`. |
| Drive letters (`X:`) and `GetDriveTypeA` | Mount point of the recorder's volume; `statvfs` for the free-space check. The destination directory is `\System\Update\` on that volume. |
| `GetVolumeInformationA` volume-gone poll | After E4 00, poll until the block device/mount disappears (e.g. the `/dev/sdX` node goes away or the mount is gone) with a sane timeout (the Windows code polls 3× with no delay — do not copy that literally; give the device time and log what happens). |
| `DM1_API_MUTEX` (named mutex, 10 s wait) | Single-instance guard for the updater itself (`flock` on a lockfile, or just document "don't run two updaters at once"). There is no device-visible effect. |
| Admin gate (SID `S-1-5-32-544` presence check; SPTI object only created for admins) | No equivalent gate on Linux. The real requirement is permission to issue `SG_IO` on the device node (root, or a udev rule granting the user access to the Olympus sg node). Do not replicate the "admin" concept. |
| `FSCTL_LOCK_VOLUME` + `FSCTL_UNLOCK_VOLUME` flush (mode 0) | `sync` / `fsync` the copied file and unmount the volume before ejecting (or `blockdev --flushbufs`). The Windows lock is a flush, not a held lock — the data must be on the medium before the trigger. |
| `CM_Request_Device_EjectA` (mode 0) | `eject /dev/sdX`, or `udisksctl power-off -b /dev/sdX`, or `sg_start --eject`. Note the eject-only path is **unproven** as a trigger on the device side (DM5-B open question) — a Linux updater should prefer the E4 path and treat eject as a fallback to test, not as a known-good trigger. |
| DSSCancel.dll / `StartAutoPlayCancel2` | Inhibit automount while the updater runs (e.g. `udisksctl` inhibition, or `systemctl stop` of the automounter for the session, or just unmount before triggering). There is no vendor driver to install. |
| HOTPLUG.DLL thread (`FUN_00403900`) | Skip entirely — inert on modern Windows, WinMe/2k-only. |
| Manifest (resource 250) + per-file size verification | The firmware + file list are already extracted (DM5-A/B). A Linux updater needs the same list for st2's ~240 files, and should verify sizes the same way (mismatch → abort, as the Windows code does). |
| `GetVersionExA` OS gate (`major > 4`) | No equivalent. Do not gate on kernel version. |
| Progress dialog / `0x465`/`0x466` messages | Replace with CLI progress output. Keep the *error-code taxonomy* (§1.2) as the updater's own exit/error reporting — it is the most precise statement of what can go wrong. |

### 3.3 Recommended Linux trigger procedure (derived from the spec)

1. Identify the recorder: USB VID `0x07B4`; mass-storage interface;
   find its block device and sg node. Confirm INQUIRY vendor
   `"OLYMPUS"` and (per DM5-A) the `E0 BE 00 40` check if the Linux tool
   wants the same pre-validation the Windows mode-1 detection does.
2. Mount the volume (or write via the block device), copy
   `t2020_firm.bin` to `/System/Update/t2020_firm.bin`, `fsync`, unmount
   (or at least `sync`). Verify the copy by size (14,242,828 B).
3. Open the sg node. Send E4 00 (CDB all zero after opcode, 256-byte
   data-in, 2 s timeout, up to 10 retries at 10 ms). Require transport
   success and SCSI status 0. Save the 256-byte response (first WORD
   big-endian) — its layout is unknown and worth capturing.
4. Poll for the volume/device to disappear (generous timeout, log the
   timing). If it does not disappear, report "update did not start"
   (the 13016 condition) and stop — do not send E4 03 blindly.
5. Wait 2 s. Send E4 03 (CDB `E4 03` + zeros, `Cdb[11] = 0`, no data,
   300 s timeout, up to 10 retries). Require transport success and SCSI
   status 0.
6. Wait 2 s, close the sg fd. The device should now be repartitioning
   and reflashing (DM5-B: Step 1 repartition + `f_mkfs`, Step 2 program
   update via `emmc_div_data_write`, then `eMMC Boot End`). Do not
   unplug until it re-enumerates or the update completes.

### 3.4 What must be captured from a live run (to finish the spec)

* The 256-byte E4 00 response (layout unknown).
* Whether E4 03 completes synchronously or the device drops off the bus
  first (i.e. whether the sg fd stays usable after E4 00 — the Windows
  code sends E4 03 on the same handle 2 s later, so the transport must
  survive the volume disappearing).
* Whether the eject-only path triggers the update at all (DM5-B open
  question; the Windows mode-0 path exists, but its device-side effect
  is unproven).
* Which PID (0x0240 vs 0x0241) is mass-storage mode, and whether the PID
  changes after E4 00/E4 03 (DM5-B/DM5-A open question).

---

## 4. Background — why the Windows updater fails (no longer the headline)

Ranked by likelihood given "elevated, copy succeeds, trigger doesn't fire":

1. **E4 00 fails or the volume doesn't drop (mode-1 error 7 → 13016).**
   §1.5. The discriminating observation is a USB trace (usbmon/Wireshark)
   while the genuine updater runs: whether E4 00 is issued, what status
   returns, and whether the volume disappears afterwards. ProcMon shows
   the `DeviceIoControl` on `\\.\X:` and the `GetVolumeInformationA`
   polls.
2. **Mode-0 lock contention (error 13015).** Only if the job is mode 0.
   `FSCTL_LOCK_VOLUME` fails when anything holds the volume open
   (indexer, antivirus, Explorer shell). Discriminator: ProcMon shows
   `FSCTL_LOCK_VOLUME` returning failure 20×; `handle.exe` / Resource
   Monitor shows the holder. Not Robbie's symptom (his message is 13016,
   which only exists on the mode-1 path).
3. **The admin gate — ruled out for Robbie, kept for completeness.**
   `FUN_0040f240` creates the SPTI object only if OS major > 4 **and**
   `FUN_0040f0c0` passes; `FUN_00401060` is the same check at wizard
   level. The check is presence-only (no `SE_GROUP_ENABLED` test), so an
   elevated admin passes it, and a UAC-filtered admin token also passes.
   The manifests are all `asInvoker` (wrapper, st1, st2 — no
   `requireAdministrator`, no `<compatibility>` section), and the outer
   wrapper launches the inner updater with **`CreateProcessW`** (imported
   from KERNEL32; no `ShellExecute`/`runas` anywhere in the wrapper), so
   the inner updater inherits the wrapper's token — running the wrapper
   as admin elevates the inner updater too, with no privilege drop in
   between. Robbie ran it as admin and it still failed, so the gate
   cannot be the cause. **[Correction of DM5-A's headline, per Robbie's
   ground truth 2026-11-26.]**
4. **Vendor-driver thread — no evidence it blocks the trigger.** DM5-A
   flagged DSSCancel.dll and a "firmware update driver". What the code
   shows: DSSCancel.dll is only an AutoPlay suppressor
   (`StartAutoPlayCancel2`, loaded when OS word > 2); no driver
   installation, INF reference, or driver load call exists on either
   trigger path. Strings 13008/13012 ("Install the driver…", "The
   firmware update driver has not been installed correctly.") have no
   corresponding code path in the trigger flows and are treated as legacy
   text. **[inference]** The "driver" in those strings most likely
   refers to the standard USB mass-storage driver, not a vendor driver.

## 5. Open questions

1. **Robbie's Windows version** — not yet stated; needed to interpret
   the volume-disappearance timing (error-7 cause 2) and the storage
   driver behaviour. (Asked, awaiting answer.)
2. **What sets `job+4` (mode 0 vs mode 1)?** Not found in st1's code.
   The two paths are fully specified, but the selection rule is unknown.
   **[inference]** It may come from the INI (`FwUpDate.ini`:
   `DeviceID=15, Type=FACTORY, Target=FIRM, Version=1.30`), from the
   detected PID, or from the outer wrapper's command line — none pinned.
3. **E4 00 256-byte response layout** — first WORD is copied out and
   byte-swapped; the rest is ignored by the host. Needs a live trace.
4. **PID 0x0240 vs 0x0241** — which is mass-storage mode (DM5-B).
5. **Does the eject-only (mode-0) path trigger the update?** Device-side
   effect unproven (DM5-B §9).
6. **E4 03 synchronicity** — whether it completes while the device is
   still on the bus, or the device drops first (affects whether a Linux
   tool can reuse one sg fd for both commands).
7. **Device-side E4 00/03 semantics** — DM5-B could not find the SCSI
   dispatch in the firmware (table-driven and/or T-Kernel
   mailbox-mediated, unproven). E4 00 = status/query and E4 03 = start
   update remain inference from the host side + the 300 s timeout.
8. **Version-id semantics** — how the device verifies the image version
   (exact match vs range vs minimum) and what `DssDecryptFileProc`
   checks. With DM5-C (running in parallel).

## Appendix — function and address index (st1Updata.exe)

| Address | Name / role |
|---|---|
| `0x403900` | HOTPLUG.DLL worker thread (WinMe/2k only; inert on modern Windows) |
| `0x403a90` | first-job accessor (jobs at `+0x18c`, count `+0x190`) |
| `0x403db0` | mode-0 volume lock/flush (`FSCTL_LOCK_VOLUME`/`UNLOCK`) |
| `0x4034a0` | OS gate wrapper (`FUN_00401040() != 0`) |
| `0x401040` | OS gate: `dwMajorVersion > 4` (OSVERSIONINFOA at `this+0xa4`) |
| `0x401060` | wizard-level admin check (presence-only SID `S-1-5-32-544`) |
| `0x405120` | mode-1 SCSI detection (INQUIRY `"OLYMPUS"`, then `E0 BE 00 40`) |
| `0x406450` | mode-0 orchestrator (copy → lock → eject → 13015 on failure) |
| `0x406770` | mode-1 orchestrator (builds progress dialog, spawns worker) |
| `0x406d50` | mode-0 USB-hub drive scan (VID `0x07B4`, PID `== job+8`) |
| `0x407c70` / `0x40a920` | sheet init (two sheet classes; OS word, DSSCancel, admin check, string load) |
| `0x408ab0` / `0x405300` | string-table loaders (sheet-B / sheet-A; IDs → fields) |
| `0x40b540` | string-table loader helper (`LoadString`-equivalent) |
| `0x40c510` | mode-0 discovery chain (drive → devnode → hub → driver-key match) |
| `0x40c9b0` | mode-0 eject (`CM_Request_Device_EjectA`) |
| `0x40e9a0` | manifest extraction (resource 250; per-file size verify) |
| `0x40ef70` | Open wrapper → slot `+0x04` |
| `0x40ef90` | Close wrapper → slot `+0x08` |
| `0x40eff0` | E4 00 wrapper → slot `+0x2C` |
| `0x40f010` | E4 03 wrapper → slot `+0x38` |
| `0x40f0c0` | SCSI-layer admin check (presence-only SID) |
| `0x40f240` | `CScsiCommand` ctor (creates SPTI object iff major>4 and admin) |
| `0x40f410` | `DM1_API_MUTEX` acquisition (retry 100 ms, up to 10 s) |
| `0x40f500` / `0x40f530` | DWORD / WORD byte-swaps (big-endian CDB params / response) |
| `0x40f630` | per-drive SCSI check (INQUIRY vendor `"OLYMPUS"`) |
| `0x40f7a0` | slot `+0x04` Open (mutex + `CreateFileA("\\\\.\\X:")`) |
| `0x40f840` | slot `+0x08` Close |
| `0x40fc20` | slot `+0x2C` E4 00 (256 B data-in, 2 s, ≤10 retries) |
| `0x40fff0` | slot `+0x38` E4 03 (no data, 300 s, ≤10 retries) |
| `0x410d60` | E4 00 caller + volume-gone poll (`GetVolumeInformationA`, 3×, errors `0x15`/`0x57`) |
| `0x410e50` | E4 03 caller (slot `+0x38`, `Cdb[11] = 0`) |
| `0x410fc0` | free-space pre-check (`GetDiskFreeSpaceExA`) |
| `0x411130` | mode-1 copy loop + post-copy trigger (posts `0x465`/`0x466`) |
| `0x411b80` | progress-dialog creation |
| `0x412ce0` | progress setter (`PBM_SETPOS 0x402` + `"%d%%"`) |
| `0x412e80` / `0x412f90` | dialog string setters (status labels / error strings) |
| `0x413170` | `0x465` progress handler (status text per wParam) |
| `0x413210` | `0x466` error handler (code → string → `AfxMessageBox`) |
| `0x413370` | `CUpdateProgress` ctor (template 106) |
| `0x4135e0` | progress-dialog worker thread (manifest extract, posts `0x466/9`) |
| `0x44e084` | `CScsiCommandSpti` vftable (20 slots; `+0x04` Open, `+0x08` Close, `+0x2C` E4 00, `+0x38` E4 03) |
| `0x44e458` / `0x44e470` | message-map entries (`0x465`→`0x413170`, `0x466`→`0x413210`) |
| `0x44e074` | device-path template `"\\\\.\\?:"` |
| `0x44d8ec` | empty-string literal (dialog string initialiser) |
| `0x44dc2c` | `"\\System\\Update\\"` destination literal |

**Work files:** `~/workspace/agent-trees/run-DM5-E/` — `dumpthree.txt`,
`dumpfour.txt`, `dumpfive.txt`, `dumpsix.txt`, `dumpseven.txt`,
`dumpeight.txt`, `dumpnine.txt`, `dumpten.txt`, `dumpthread.txt`,
`disasm_e.txt`, `str13016.txt`, `msghandler.txt`, `outerlaunch.txt`,
`res206.bin`, Ghidra scripts `DumpThree`–`DumpTen`, `DumpThread`,
`FindMsgHandler`, `OuterLaunch`. Ghidra project reused:
`~/workspace/agent-trees/run-DM5-A/ghidra_proj/DM5.gpr`
(program `st1Updata.exe`); outer wrapper project
`~/workspace/agent-trees/run-DM5-E/ghidra_proj_outer/DM5E_OUTER`.
