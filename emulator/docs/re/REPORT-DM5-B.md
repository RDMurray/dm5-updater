# REPORT-DM5-B — Olympus DM5 firmware, device side of the update trigger

**Agent:** DM5-B. **Date:** 2026-11-26 (evening). **Status:** complete as far as static analysis can take it; the SCSI dispatch itself was **not** found — see §7 and §9. Nothing in this report is invented: every device-side claim cites an address, a string, or a named negative search, and anything inferred from the host side (DM5-A) is labelled inference.

**Deliverable for the parent:** the device side of the trigger. DM5-A established the host side (updater sends `E4 00` then `E4 03` over SPTI, plus a secondary eject path). This report establishes what the firmware *is*, what its update engine does step by step, what it validates in the `.bin`, and — honestly — that the exact SCSI dispatch and the E4 00/E4 03 handler addresses could not be located statically despite an exhaustive search. The replacement-updater guidance in §8 is built only on what is established plus DM5-A, and it flags every unproven step.

---

## 1. Summary

| Question | Answer |
|---|---|
| Image | ARM little-endian, ARMv5T, raw binary, no header/ELF, load base **0xFFFF0000** (ARM high vectors, 32-bit wraparound: file offset N → VA (0xFFFF0000+N) mod 2^32). 14,242,828 bytes. Firmware **Ver 1.300**. Runs on **T-Kernel (μITRON)** — `tk_cre_mbx`, `tk_get_mpf`, `tk_snd_mbx`, `tk_rcv_mbx` throughout. |
| Update engine | Fully recovered **as a step sequence from strings** (file 0x1c4854–0x1c4eea): unmount FS → locate update file → remount → **Step 1: repartition + `f_mkfs`** → **Step 2: program update, `emmc_div_data_write`** → `eMMC Boot End`. The `.bin` is opened, stat'ed, header-checked (block num, version id, self id), **decrypted and verified** (`DssDecryptFileProc`) before any write. |
| Update path | `D:/system/update/t2020_firm.bin` (file 0x3d2fc, VA 0x2d2fc). |
| `TrgtCtrlBeginUpdateRequest` etc. | **Correction to DM5-A's assumption: these are DISPLAY-control functions, not firmware-update functions** (§3). |
| SCSI dispatch (E4 00 / E4 03 handlers) | **NOT found.** Exhaustive search (§7): no CMP-immediate, no MOV-immediate, no string xref, no jump-table candidate located. The E0/E4 CMP sites in the image are **UTF-8 lead-byte checks**, not opcode dispatch; the E4/E5 pairs are generic key→pointer lookups. |
| E4 00 / E4 03 semantics | **Not established device-side.** Best inference from host side + engine strings is in §8, labelled as inference. |
| Replacement updater | Can be specified for the *host* side (exact CDBs, order, preconditions) from DM5-A + the device-side constraints found here (§8). The `.bin` must be byte-identical; the device validates/decrypts it. Whether E4 03 alone (without E4 00) works, and the exact 256-byte E4 00 payload, are **unproven — live-device probe required** (§9). |

---

## 2. Image identification

**File:** `~/workspace/agent-trees/run-DM5-A/extracted/st1_firmware.bin` (this is `t2020_firm.bin`, the file the updater copies).
- Size **14,242,828 bytes**. SHA-256 `1a47a53e0913efe23b78a89a48d5458b2b98b2b1455f266c55449b5c786410e9` (recomputed 2026-11-26, matches DM5-A).
- No ELF header, no PE header, no footer/checksum trailer (tail is all zeros). Raw binary.
- Two nonzero runs: **0x0–0x480000** (code + data) and **0x4a0000–0xda0000** (data only — strings/tables/resources/TTS data), separated by a 128 KB zero gap at 0x480000–0x4a0000.

**Architecture:** ARM little-endian, ARMv5T (Ghidra language `ARM:LE:32:v5t`). Thumb code is present in the image as bytes (e.g. near file 0x3450) but Ghidra's function map finds **7,619 functions, all ARM, 0 Thumb** — the executing code is ARM; the Thumb-looking bytes in the second region are data mis-decoded (see §7).

**Entry / vectors:** ARM exception vector table at file offset 0. First word `77 00 00 eb` = `BL` to file offset **0x1E4**. Vectors at 0x00–0x1C branch to file offsets 0x1E4, 0x5F0, 0x2B8, 0x700, 0x3A4, 0xAD4, 0x38C, 0x8FC.

**Load base — 0xFFFF0000 (high vectors), with 32-bit wraparound.** File offset N maps to VA (0xFFFF0000 + N) mod 2^32: offsets < 0x10000 land at 0xFFFF0000–0xFFFFFFFF, offsets ≥ 0x10000 land at VA = offset − 0x10000. How derived:
- A candidate-base test counting references to known strings gave 40 hits for base 0xFFFF0000 vs 0 for base 0, 0x80000000, 0xA0000000 and all others (most of the 40 were later shown to be false positives from data tables, so this alone is weak).
- **Decisive confirmation:** exactly one genuine DATA xref in the whole image — the string `UpDate Conrol OPEN` (file 0x12038) is referenced from VA 0x6910c inside `FUN_00068ffc`, as the literal word `0x00002038` = wrap VA of file 0x12038. Under any other base that literal would point at the wrong string. A second, independent check: the CMP at VA 0x27d004 matches file offset 0x28d004 (0x28d004 − 0x10000 = 0x27d004), consistent with the same mapping.
- Reset-handler literals corroborate the address space: MMIO 0xA0000078, stack top 0xA001FFF0 (128 KB region 0xA0000000–0xA0020000), reset-handler literal at file 0x57C = 0xC0110000 (writes 0x79 to [0xC0110000+4]).

**RTOS:** T-Kernel (μITRON). The `tk_*` mailbox/memory-pool APIs (`tk_cre_mbx`, `tk_get_mpf`, `tk_snd_mbx`, `tk_rcv_mbx`, `tk_get_mpl`) appear throughout, including in the display-control and DSS-core tasks. This matters because the update is almost certainly driven by a **task/message** (mailbox post), not by a direct function call from the USB stack — which is one reason the dispatch is hard to find statically (see §7).

**Version:** `Ver 1.300` at file 0x492bb and 0x696ee. Build path `D:\work\T2020_120\build\olympus\source\sys_boot\app_main.c` at file 0x3447.

**Ghidra project:** `~/workspace/agent-trees/run-DM5-B/ghidra_proj/DM5B`, program `part2_main.bin` (split: `part1_vectors.bin` first 64 KB, `part2_main.bin` the rest; part2 imported at base 0 as block `main`, part1 added as block `vectors` at 0xFFFF0000 by `AddHighVectors.java`). The second auto-analysis run (4G heap, 1800 s timeout) saved the program with disassembly + decompiler output. Scripts in `~/workspace/agent-trees/run-DM5-B/ghidra_scripts/` (copies in the Ghidra install's `Ghidra/Features/Base/ghidra_scripts/`): `AddHighVectors.java`, `ProbeXrefs.java`, `DumpRange.java`, `DumpDisasm.java`, `ForceDisasm.java` (fixed 2026-11-26: `getNumAddresses()` returns `long`), `FindCmp.java`, `FindImm.java`, `FuncMap.java`.

---

## 3. Correction: `TrgtCtrl*Update*` are DISPLAY functions, not firmware-update functions

DM5-A's report named device-side functions `TrgtCtrlBeginUpdateRequest`, `EnableUpdate`, `EndUpdateRequest` from strings in the firmware. **That reading is wrong.** The strings sit at file 0x213014–0x21406c in a family that is unambiguously display control:

- `TrgtCtrlBeginUpdateRequest`, `TrgtCtrlEnableUpdate`, `TrgtCtrlEndUpdateRequest` alongside `TrgtCtrlSetColorKey`, `TrgtCtrlSetAlpha`, `TrgtCtrlEnableLayer`, `TrgtCtrlGetAlpha`.
- All use the same `tk_cre_mbx` / `tk_get_mpf` / `tk_snd_mbx` / `tk_rcv_mbx` mailbox error pattern, and belong to task `TrgtCtrlTsk` ("Draw request was reserved", "Reserved request was processed").
- "Update" there means **screen/display update** (begin/end a display-update request, enable the update layer), not firmware update.

The real firmware-update code is the engine in §4 and the control module in §5. Do not use the `TrgtCtrl*` names for the firmware-update path.

---

## 4. The update engine (device side) — step sequence recovered from strings

The update engine's log strings sit at **file 0x1c4854–0x1c4eea (wrap VA 0x1b4854–0x1b4eea)**, in execution order. There are three copies of the step sequence in the image (the main one below; a shorter "Close + Setup FileSystem" copy at file 0x3cee4–0x3d130; and a remount-only copy at file 0x1c7334–0x1c769b). The main sequence:

```
step: disk_unmount()
step: FSFexit()
step: ITF_FileSystemEnd()
step: mmcDriverExit()
system/update/                                    (path fragment, file 0x1c491c)
step: update file ********  %s                     (file 0x1c4944 — the %s is the path)
step: disk_mount()
step: FsSetupDisk :EMMC
step: FsSetupDisk :mSD
---------- Setup FileSystem ----------
step: mmcDriverInit()
step: ITF_FileSystemInit()
step: FSFinit()
****** eMMC Boot Start ******
<<Step1 partition div>>
---------- Close FileSystem ----------
---------- Partition Devide ----------
step: f_mkfs()
---------- Drive mount ---------------
<<Step2 update>>
---------- Program Update ------------
---------- file Copy -----------------
step: emmc_div_data_write()
****** eMMC Boot End ******
UpdateDefaultInfo_BKPINF
file update
```

What this says, step by step (this is a reading of the log strings, not a disassembly of the engine — the engine's code was not located, see §7):

1. **Tear down the filesystem** — `disk_unmount`, `FSFexit`, `ITF_FileSystemEnd`, `mmcDriverExit`. The running FS is closed so the eMMC can be repartitioned.
2. **Locate the update file** — `step: update file %s` with the path under `system/update/` (the full path string is `D:/system/update/t2020_firm.bin`, §5).
3. **Bring the filesystem back** — `disk_mount`, `FsSetupDisk:EMMC`, `FsSetupDisk:mSD`, then `mmcDriverInit`, `ITF_FileSystemInit`, `FSFinit`.
4. **Step 1 — repartition**: `eMMC Boot Start`, close FS, `Partition Devide`, **`f_mkfs()`** — the eMMC is reformatted with a new partition layout. This is destructive and is the point of no return.
5. **Step 2 — program update**: `Program Update`, `file Copy`, **`emmc_div_data_write()`** — the firmware image is written into the eMMC partitions.
6. **Finish**: `eMMC Boot End`, `UpdateDefaultInfo_BKPINF` (update the default/backup info block), `file update`.

The 300-second timeout DM5-A found on the host-side `E4 03` command is consistent with this: a full repartition + reflash takes minutes, and the host waits up to 300 s for the command to complete.

**Nearby content paths** (file 0x1c4f58–0x1c515c) show what lives on the `b:/system/` volume after the update: `ol_guide/*` (language guides), `nuance/asr/ctx/*` and `nuance/asr/models/*` (speech-recognition acoustic/language models) — i.e. the update also refreshes the ASR/TTS content, not just the bootloader/kernel. `LINGDB` is a linguistic-database module, not update-related.

### 4.1 The `.bin` is validated, decrypted and verified before any write

`DssDecryptFileProc` error strings (file 0x1c2ff–0x1c898, wrap VA 0x1b2ff–0x1b898), in order:

```
Invalid Param.
infile format is not supported.
outfile format is not supported.
malloc failed.
dss_fopen(infile) failed.
dss_fstat failed.
Invalid infile size.
dss_fread failed.
Invalid header block num.
Invalid version id.
Invalid self id.
dss_fopen(outfile) failed.
dss_fwrite failed.
DssCryptInitEncrypt failed.
Verify failed.
DssCryptDecrypt failed.
```

Plus `infile=` / `outfile=` (file 0x1cb0c / 0x1cb14) and the `DssCoreTsk : tk_snd_mbx failed` / `unknown message` strings (file 0x1cb20 / 0x1cb44) — the decrypt runs in a T-Kernel task (`DssCoreTsk`) driven by mailbox messages.

Consequences for a replacement updater (see also §8):
- The `.bin` is **not** a raw image the device blindly writes. It is opened, stat'ed, read, and checked for: supported format, valid size, valid **header block number**, valid **version id**, valid **self id** — then **decrypted** (`DssCryptDecrypt`) and **verified** (`Verify failed`).
- The `.bin` the updater copies **must be byte-identical** to the genuine `t2020_firm.bin` (the 14,242,828-byte `st1_firmware.bin` analysed here). A re-packed, re-signed or hand-built file will fail the header/version/self-id checks and the decrypt/verify step. There is no evidence the device accepts an unsigned or differently-encrypted image.
- The `0x77` firmware header word DM5-A flagged is believed to be the reset-vector `BL` offset (the first word of the image is `77 00 00 eb` = `BL` to 0x1E4); it is not a separate checksum field. No separate checksum trailer exists (tail is zeros).

---

## 5. The update control module and the update path

**Update path string:** `D:/system/update/t2020_firm.bin` at file **0x3d2fc** (wrap VA 0x2d2fc). This is the device-side path DM5-A predicted. Nearby (file 0x3ce00–0x3d300): source path `D:\work\T2020_120\build\olympus\source\update\com\update_op.c` (file 0x3ce8b), `eMMC UPDATE OK` (file 0x3cf1c), `step: mmcDriverFileIf()` (file 0x3cee4), and the `update_op` step copy (§4).

**Update control (`UpDate Conrol`, sic) — the one module with a confirmed code xref.** The console UPDATE command strings sit at file 0x11ed4–0x12038 (wrap VA 0x1ed4–0x2038):

```
[HELP] UPDATE :
UPDATE Execute command :
 <%s> /
help
Exec UpDate Log function / up, log, on/off
UpDate Set Config / up, set, number
UpDate number   '%x ' /        status   '%x '
UpDate Conrol CLOSE / CLOSE State   '%x '
UpDate Conrol OPEN  / OPEN State   '%x '
 key   function   arg1   arg2   arg3
 up    help ...
 up    open ...
```

The function `FUN_00068ffc` (VA 0x68ffc, file 0x78ffc) is part of this module. It is a **state machine over a control block**: it checks bytes for `'A'` (0x41) and `'U'` (0x55), transitions them to `0x55` (`'U'`) and `0x46` (`'F'`), uses 12-entry wraparound counters (stride 0x1c and 0x10), and calls `FUN_00068dc2`, `FUN_00068d1e`, `FUN_00068ce8`, `FUN_001f1a3a`, `FUN_00208ca0`. It logs `UpDate Conrol OPEN` via `FUN_00068ce8(param_1, DAT_000690f4, 0x370)` — and `DAT_000690f4` is the literal `0x00002038`, the **only genuine string xref in the whole image** (see §2, §7). The `up open` / `up close` console sub-commands open/close this update control; `up log` toggles its logging; `up set` / `up number` set a number/status.

**USB console commands** nearby (file 0x11890): `USB Execute command:`, `usb vbuslog on/off`, `host_detach/attach`, `dev_detach/attach`; source paths `usb_mng/com/usb_mng_op.c` (file 0x1fa8af), `usb_mng_obj.c` (file 0x4391e4).

**`UPDATE Execute command:`** also appears at file 0x12438 and 0x12bfc (two further copies of the console command table).

---

## 6. USB / mass-storage layer (what the host talks to)

**USB descriptors** at file **0xc640b0** (wrap VA 0xc540b0). Device descriptor decoded from the bytes at 0xc640b0:

```
12 01 00 02 00 00 00 40 b4 07 41 02 00 01 01 02 03 01
bLength=0x12, type=0x01 (device), bcdUSB=0x0200 (USB 2.0),
bDeviceClass/SubClass/Protocol=0, bMaxPacketSize0=0x40 (64),
idVendor=0x07B4, idProduct=0x0241, bcdDevice=0x0100,
iManufacturer=1, iProduct=2, iSerialNumber=3, bNumConfigurations=1
```
Followed by a config descriptor (`09 02 c2 00 03 01 00 c0 02 00` — wTotalLength 0x00c2, **3 interfaces**). A second PID **0x0240** appears in the descriptor area as well (DM5-A's mode question — which PID is mass-storage mode — is still open; see §9). Nearby strings: `OLYMPUS IMAGING CORP.` (file 0xc6413f), `DIGITAL VOICE RECORDER` (file 0xc6415f), `SpeakerControl(DVR)/MicrophoneControl(DVR)` (file 0xc6417f).

**SCSI INQUIRY vendor string:** `OLYMPUS ` at file **0x1ba7c** (wrap VA 0xba7c), 8 bytes padded — this is what the device returns in the INQUIRY vendor field, matching DM5-A's host-side check (`INQUIRY` vendor must be `"OLYMPUS"`).

**CBW/CSW signature table:** the 8 bytes `USBCUSBS` at file **0x1bfcf4** (wrap VA 0x1afcf4) — the CBW signature `USBC` (0x43425355) immediately followed by the CSW signature `USBS` (0x53425355). This is the mass-storage transport's signature table. A second `USBC` occurs at file 0x1d1f68. (Four other `0x43425355` word hits at file 0x11914/0x11954/0x11a38/0x11a80 are false positives — they are the `USBControl_Host/Device … HOST_DETACH/ATTACH … ER='%x '` log strings, whose first four bytes happen to be `USBC`.)

**USB control log strings** (file 0x11914–0x11a80): `USBControl_Host  HOST_DETACH   ER ='%x '`, `USBControl_Host  HOST_ATTACH   ER ='%x '`, `USBControl_Device  DEVICE_DETACH   ER ='%x '`, `USBControl_Device  DEVICE_ATTACH   ER ='%x '`.

---

## 7. The SCSI dispatch — NOT found (negative result, with the evidence)

This is the part of the task that did **not** land. The dispatch — where an incoming CDB is parsed and `E4 00` / `E4 03` are routed to handlers — could not be located by any static method tried. The evidence for the negative is exhaustive enough to report, because it rules out the obvious mechanisms and narrows the next probe.

### 7.1 What was searched

| Search | Method | Result |
|---|---|---|
| String xrefs (14 key strings, both addressing models) | `ProbeXrefs.java` — `getReferencesTo` for the update path, `eMMC UPDATE OK`, `step: mmcDriverFileIf()`, `OLYMPUS` vendor, USB descriptors, `UpDate Conrol OPEN`, `UPDATE Execute command`, `TrgtCtrlBeginUpdateRequest` error, update-engine strings, `DssDecryptFileProc` errors, `update_op.c`, `Program Update`, `Step2 update`, `eMMC Boot Start` | **0 xrefs for 13 of 14 strings under both models**, before and after force-disassembly. Only `UpDate Conrol OPEN` (wrap VA 0x2038) has xrefs: a DATA xref from 0x6910c inside `FUN_00068ffc` and a WRITE xref from 0x99ddac (no function; likely spurious). |
| Raw word search for string VAs | Python scan of the whole file for each string's VA as a 4-byte little-endian word, under 10 candidate bases (0x0, 0x10000000, 0x20000000, 0x40000000, 0x80000000, 0xA0000000, 0xC0000000, 0xFFFF0000, 0xE0000000, 0x90000000) | **0 hits** (excluding the string's own bytes) for every base except single coincidental hits (1 string each for 0x10000000, 0xFFFF0000, 0xE0000000 — random 4-byte collisions, not references). |
| Force-disassembly of gap regions | `ForceDisasm.java` (fixed: `getNumAddresses()` returns `long`) — disassembled 5 regions with seeds: dispatch [0x27c000,0x27e000) +16 addrs; second cluster [0x28a000,0x28c000) +364 addrs; update engine [0x1b4000,0x1b6000) +24; update_op [0x2c000,0x2e000) +16; console/boot [0x0,0x3000) +0. Then re-ran `ProbeXrefs`. | Xrefs **still 0**. The missing xrefs are not an artifact of undisassembled code in those regions. |
| CMP-immediate scan (whole program) | `FindCmp.java` — every `CMP/CMN/TST/TEQ` immediate equal to 0x12, 0xE0–0xE5 | **335 hits.** Every E4/E5 hit is accounted for below (§7.2); none is a SCSI opcode dispatch. |
| Non-CMP immediate scan (whole program) | `FindImm.java` — every other instruction with a scalar operand 0xE4/0xE0/0xE2/0x12 | **9,346 hits.** All `MOV #0xE4` hits are sizes/counts or stack-frame arithmetic (`add/sub sp,#0xe4`, `add rX,#0xe4` as structure offsets), not an opcode loaded for comparison. |
| MOVW/MOVT scan | Raw scan for `0xE30xxxxx` / `0xE34xxxxx` in the code run | **0 MOVW, 1 MOVT** (at file 0x1e1ab4, a false positive in data). Addresses are not built with MOVW/MOVT. |
| Function map | `FuncMap.java` — all functions by VA range and mode | **7,619 functions, all ARM, 0 Thumb.** There is no Thumb code to hide the dispatch in. |
| Second region (file 0x4a0000–0xda0000) | String sampling + function density | Data/resources (TTS/Nuance strings, fonts, tables). The "function clusters" there (e.g. 339 at VA 0x5c0000–0x600000) sit in data whose strings are garbage (`d'''d'''d'''…`) — auto-analysis false positives, not code. The Thumb-looking CMP hits there (e.g. VA 0xb43a08, 0xc61a6e) are data bytes mis-decoded as Thumb. |

### 7.2 The E4 CMP sites are not SCSI dispatch — each one accounted for

- **VA 0x27d004 (`cmp r0,#0xe4`), 0x27ce9c/0x27cffc (`cmp r0,#0xe0`), and the duplicate at VA 0x3aa174/0x3aa17c** — these are **UTF-8 lead-byte range checks**, not opcode compares. The pattern is `ldrb r0,[...]; cmp r0,#0xe0; bcc <else>; cmp r0,#0xe4; bhi <else>` — a *range* test 0xE0 ≤ byte ≤ 0xE4 (3-byte UTF-8 leads), followed by calls to `FUN_0012685c` and `FUN_00125cf0` (a UTF-8 encode/decode pair). The function at VA 0x27d08c (immediately after) is a Shift-JIS/Japanese string processor (`sub r0,#0xa1; cmp r0,#0x2e` — JIS X 0208 lead-byte range). `FUN_00274314` (containing the E0 compares at VA 0x2743f0/0x274aac) is a UTF-8 decoder. The 0x3aa100 function is a byte-for-byte duplicate of the 0x27cfdc text function (same calls, same 0x164 stack frame, same epilogue) — the text library is linked into multiple modules.
- **VA 0x28b0f0 (`cmp r1,#0xe4`) / 0x28b0f8 (`cmp r1,#0xe5`) and VA 0x28bfa0 (`cmp r0,#0xe4`) / 0x28bfa8 (`cmp r0,#0xe5`)** — these are inside a large **key→pointer lookup function** (a linear chain of `cmp rX,#imm; beq <ldr r0,[table]; bx lr>` over 30+ keys: 0x65, 0x4C, 0x4D, 0x36, 0x44, 0x3D, 0x48, 0x52, 0x42, 0x46, 0x66, 0x67, 0x6E, 0x6F, 0x99, 0x3B, 0xA5, 0xBF, 0xF8…0xC8, 0xE4, 0xE5…). A SCSI dispatch would test a small opcode set (0x12, 0xE0, 0xE2, 0xE4); this tests ASCII letters and a spread of high bytes. It is a generic lookup (command/font/resource table), not CDB dispatch.
- **VA 0x28ab58 (`cmp r0,#0xe2`), 0x29b0b4/0x29bf64, 0x2843f0/0x284884/0x284aac/0x28ce9c/0x28cffc (`cmp #0xe0`)** — same families (UTF-8 / lookup), in regions that decompile to text processing.

### 7.3 Why the dispatch resists static location (best explanation, not proven)

Three facts together explain it:
1. **The firmware does not reference its strings (or, by extension, its tables) by absolute address words** — 13 of 14 key strings have zero references under every base, and the one exception (`UpDate Conrol OPEN`) is referenced by a single function. The code that uses the update strings must reach them by a mechanism that leaves no absolute-address word in the file (a runtime-built pointer, a base-register-relative access, or a table that is itself constructed at startup). Whatever that mechanism is, it also hides the dispatch's handler table.
2. **The dispatch is probably table-driven, not CMP-driven.** A SCSI opcode dispatch is most naturally a jump table indexed by CDB[0] (`LDR handler, [table, opcode, LSL #2]`), which contains no `0xE4` immediate at all. No such table was identified — the table's entries are function pointers, and without knowing the table's base the entries are indistinguishable from the many other pointer words in the data regions.
3. **The update is likely driven by a T-Kernel mailbox message**, not a direct call from the USB stack. The `DssCoreTsk` and `TrgtCtrlTsk` tasks are mailbox-driven, and the update control is a state machine (`FUN_00068ffc`). If E4 03's handler merely posts a message ("start update") to the update task, the handler itself is small and its connection to the engine is a message ID, not a call — invisible to a call-graph search.

None of (1)–(3) is proven; they are the best explanation for the negative results. The dispatch may also live in a region that was never disassembled because no function entry was ever found there (the auto-analysis only follows reachable code, and a task entry reached only via a task table would be missed).

---

## 8. E4 00 and E4 03 — what can and cannot be said

### 8.1 Established (host side, DM5-A — not re-derived here)

- After copying `t2020_firm.bin` to `\System\Update\`, the updater opens `\\.\X:` and sends via `IOCTL_SCSI_PASS_THROUGH`:
  1. **`E4 00`** — CDB all-zero after opcode, data-in **256 bytes**, 2 s timeout. Failure = post-copy error 7.
  2. **`E4 03`** — CDB `{E4, 03, 00, …}` (Cdb[11]=0), **no data**, **300 s timeout**. Failure = post-copy error 8.
- The secondary path (mode 0) is a safe-removal eject (`CM_Request_Device_EjectA`); the primary path (mode 1) is the SCSI pair above.
- The SCSI path is admin-gated on recent Windows (SPTI object only for BUILTIN\Administrators) — the most likely reason the updater fails on recent Windows.

### 8.2 Inference for the device side (labelled — not established by disassembly)

- **E4 00 is most plausibly a status/query read.** The 256-byte data-in, the 2 s timeout, and the fact that it is sent *before* E4 03 and its failure is a distinct error (7) all point to: "read the device's update state / readiness" (e.g. current firmware version, whether a valid update file is present, whether the device is in a state to accept an update). The exact 256-byte layout is **unknown** — no handler was found, so no field offsets can be given. It may also serve as a "are you the updater target" probe (the host checks the first 2 bytes as a WORD, per DM5-A).
- **E4 03 is most plausibly "start the update".** It carries no data and has a 300 s timeout, which matches the engine in §4: a full eMMC repartition (`f_mkfs`) + reflash (`emmc_div_data_write`) takes minutes. E4 03 most likely posts a "start update" message to the update task (or sets a flag the update task polls), and the task then runs the §4 sequence. Whether E4 03 reboots the device first, runs the engine inline in the USB task, or returns immediately and lets the engine run asynchronously is **unknown**.
- **Error paths (from the engine's checks, §4.1 — established as checks, not as E4 03's exact response):** if E4 03 arrives with no valid `.bin` in place, the engine's file-open/validation (`dss_fopen(infile)`, `dss_fstat`, header/version/self-id checks, decrypt, verify) fails and the update aborts — most likely with an error status on the E4 03 command itself (host error 8) and no write performed. The `f_mkfs` step is the point of no return: a failure *after* it leaves the eMMC reformatted but not (fully) reprogrammed. What happens if E4 00 is skipped (E4 03 sent first) is **unknown** — the host always sends E4 00 first, and there is no evidence the device requires it.
- **What the 300 s timeout covers (inference):** the whole §4 sequence from E4 03's receipt to the engine finishing (`eMMC Boot End` + `UpdateDefaultInfo_BKPINF`), i.e. repartition + reflash, not just the command's acknowledgement.

### 8.3 Replacement-updater implications (what to send, what must be true)

Based on DM5-A (host side) + the device-side constraints established here. Steps marked **[unproven]** need live-device confirmation (§9).

1. **Preconditions on the recorder:**
   - The recorder must be in **mass-storage mode** (the mode where it exposes the volume and answers SCSI). Which PID that is — **0x0240 vs 0x0241** — is still open (DM5-A §6); the descriptor at file 0xc640b0 shows **0x0241**, and 0x0240 also appears in the descriptor area. Confirm on the live device with `lsusb` before sending anything.
   - The firmware file must already be in place at **`D:/system/update/t2020_firm.bin`** (the device-side path, §5) — i.e. copied to `\System\Update\t2020_firm.bin` on the mounted volume, exactly as the Windows updater does. The device does **not** receive the firmware over SCSI; the SCSI commands only trigger it. **[Unproven]** whether the file must be the *only* content in `\System\Update\` or whether other files there are tolerated.
   - The volume should be cleanly unmounted/synced before the trigger (the engine unmounts the FS itself as its first step, but a dirty host-side cache could leave the file incomplete).
2. **Commands to send, in order** (exact CDBs from DM5-A):
   - `E4 00` — CDB all-zero after opcode, data-in 256 bytes, 2 s timeout. Read the 256 bytes; the host checks the first 2 bytes as a WORD. **[Unproven]** what the 256 bytes contain and what values mean "ready" vs "not ready" — a replacement should log them and, on a first run, compare against a known-good update (e.g. the 1.30 image on a device already at 1.30) before proceeding.
   - `E4 03` — CDB `{E4, 03, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00}`, no data, **300 s timeout**. Then wait: the device repartitions and reflashes. Do not disconnect, do not send further SCSI commands, and do not power-cycle until the command completes or the 300 s expires. The device will likely disconnect/re-enumerate (possibly with a different PID) when done.
   - Linux: `sg_raw /dev/sgN E4 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 -r 256` then `sg_raw /dev/sgN E4 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 -t 300` (confirm the `sg_raw` CDB-length/timeout flags against `sg_raw --help`; the CDB is 16 bytes). Run as root or with the sg device permissions; on recent Windows the equivalent needs elevation (the admin gate DM5-A found) and the same SPTI path.
3. **The `.bin` itself:**
   - Must be **byte-identical** to the genuine `t2020_firm.bin` (14,242,828 bytes, SHA-256 `1a47a53e…410e9`). The device validates the header (block num, version id, self id), decrypts it and verifies it (§4.1). There is no supported way to supply a modified, re-signed or differently-encrypted image.
   - The file the updater copies is the image analysed here (`st1_firmware.bin`); it is the payload, not a container — it *is* the firmware the device writes to eMMC after decrypt/verify.
4. **Secondary (eject) path:** if the SCSI path is unavailable, the updater's mode-0 path is a safe-removal eject after the copy. Whether an eject alone (without any SCSI command) triggers the update on the device is **unproven** — DM5-A's reading is that the eject is the trigger in mode 0 because the device notices the disconnect, but the device-side code that would notice it and start the engine was not located. Do not rely on the eject path for a replacement updater until it is tested live.

---

## 9. Open questions (with the precise next probe for each)

1. **Where is the SCSI/CDB dispatch, and what are the E4 00 / E4 03 handler addresses?** — Not found (§7). *Next probe:* a **live USB trace**. Put the recorder in mass-storage mode, capture the USB traffic (usbmon/Wireshark or a hardware analyser) while the genuine updater (or `sg_raw`) sends E4 00 and E4 03, and record the exact CSW status and the 256-byte E4 00 payload. That gives the ground truth for the payload layout and for whether E4 03 completes synchronously (300 s) or returns early. In parallel, statically: search for a **jump table** — scan the data regions for a 256-entry (or opcode-range) table of pointers into the wrap VA range, and check whether any table's entries point at the USB/MSC code; and force-disassemble around the **task tables** (T-Kernel task entry points are reached via tables, not calls, so the MSC task entry may never have been disassembled).
2. **What does the 256-byte E4 00 response contain?** — Unknown. *Next probe:* live capture (Q1). Send E4 00 to a device at a known firmware version and dump the 256 bytes; repeat after a version change if possible to see which fields are version/state.
3. **Does E4 03 work if E4 00 is skipped?** — Unknown. *Next probe:* live test — send E4 03 alone (with a valid `.bin` in place) on a spare/test device and observe whether the update starts. (Do not do this on a device whose firmware you cannot recover.)
4. **Which PID is mass-storage mode — 0x0240 or 0x0241?** — Open (DM5-A §6). *Next probe:* `lsusb -v` on the live device in each of its USB modes; match the descriptor at file 0xc640b0 (which shows 0x0241) against the mode that exposes the volume.
5. **How does the firmware reference its strings/tables (no absolute-address words)?** — Systematic, unexplained (§7.1). *Next probe:* pick a function that must use a string (e.g. a log call) and trace its pointer operand back through the registers to its origin — this will reveal whether the mechanism is a runtime-built table, a base register, or something else. This is also the key to finding the dispatch table.
6. **What is the `0x77` firmware header word?** — Believed to be the reset-vector `BL` offset (first word `77 00 00 eb`), not a checksum. *Next probe:* confirm by checking that the first word's `BL` target (file 0x1E4) is the reset handler (disassemble file 0x1E4–0x2B8 and confirm it sets up the stack/MMIO found at file 0x57C).
7. **Does the eject-only path trigger the update?** — Unproven (§8.3.4). *Next probe:* live test — copy a valid `.bin`, eject, and watch (serial/USB) for the engine's `eMMC Boot Start` sequence. Needs a recoverable test device.
8. **What are the mode-flag setter and the 48-byte st2 entries (DM5-A §6)?** — Not addressed here (host-side updater internals, outside the device-side task). Carried over from DM5-A.

---

## 10. Work log (methods, for reproducibility)

- **Read REPORT-DM5-A.md first** (§6 open questions set the device-side targets). Firmware `st1_firmware.bin` confirmed (size/SHA above).
- **Ghidra 12.2, JDK 25** (`~/tools/ghidra_12.2_PUBLIC`, `~/tools/jdk-25.0.5+8`). First headless import (2G heap) wedged in `FindNoReturnFunctionsAnalyzer` (verified by three `jstack` dumps ~60 s apart, pinned to lines 472/490; project DB stuck at 20 KB); killed, relaunched with `GHIDRA_HEADLESS_MAXMEM=4G` and `-analysisTimeoutPerFile 1800` — completed with "Analysis timed out at 1800 seconds" but "Save succeeded". Lessons: `JAVA_HOME` must be on PATH; project dir must exist before creation; heap via `GHIDRA_HEADLESS_MAXMEM`; script args are separate tokens.
- **Force-disassembly:** `ForceDisasm.java` initially failed to compile (`getNumAddresses()` returns `long`, not `int` — line 39); fixed (`long total`, `long n`), re-ran on 5 regions (results in §7.1). The disassembler refuses seeds sitting on data code units with count 0 — a clearing pass would be needed for those spots, but the regions that mattered were already disassembled.
- **Scans:** `ProbeXrefs.java` (14 strings × 2 models, before and after force-disassembly), `FindCmp.java` (335 CMP hits), `FindImm.java` (9,346 non-CMP immediate hits), `FuncMap.java` (7,619 functions, all ARM), plus raw Python word scans for string VAs under 10 bases and a MOVW/MOVT scan. All outputs in `~/workspace/agent-trees/run-DM5-B/` (`probe_xrefs.txt`, `probe2.log`, `findcmp.txt`, `findimm.txt`, `funcmap.txt`, `force1.txt`–`force5.txt`, `dis_c1.txt`–`dis_c4.txt`, `dis_d1.txt`–`dis_d4.txt`, `dis_e1.txt`, `dis_f1.txt`–`dis_f3.txt`, `dispatch_range.txt`, `update_engine_range.txt`, `update_op_range.txt`, `all_strings.txt`).
- **Key disassembly reads:** the UTF-8 range-check functions (VA 0x27cfdc–0x27d060, VA 0x3aa100–0x3aa1ec), the key→pointer lookup (VA 0x28ae00–0x28b100, 0x28bf80–0x28c000), `FUN_00068ffc` (update control state machine), the update-op/audio regions (VA 0x2c000–0x2e000, 0x1b4000–0x1b6000 — both decompile to non-update code: an audio decoder and table managers, confirming the strings are not near their code).

---

## 11. Files

- **This report:** `~/workspace/agent-trees/REPORT-DM5-B.md`
- **Workdir:** `~/workspace/agent-trees/run-DM5-B/` (Ghidra project `ghidra_proj/DM5B`, scripts in `ghidra_scripts/`, all scan/disassembly outputs listed in §10)
- **Firmware:** `~/workspace/agent-trees/run-DM5-A/extracted/st1_firmware.bin`
- **Host-side companion:** `~/workspace/agent-trees/REPORT-DM5-A.md` (the updater, the exact CDBs, the admin gate, the eject path)
