# REPORT-DM5-A — Olympus DM-5 firmware updater reverse engineering

**Agent:** DM5-A · **Date:** 2026-11-26 · **Status:** FINAL — Phase 0 + Phase 1 complete,
Phase 2 sketch included

## Goal

Find the exact trigger command the official Windows updater sends to the Olympus DM-5
(codename PJ-10, platform T2020) recorder to reboot it into update mode, so a replacement
updater can be built that works on Linux or recent Windows. Known from Robbie: the updater
puts a file in place on the recorder's filesystem; what no longer works on recent Windows
is whatever command it sends the recorder to reboot into update mode. The trigger happens
**after** the firmware `.bin` upload.

This project is UNRELATED to the PacMate Omni and BrailleNote Apex projects — different
device, different vendor; no findings from those carry across.

## Answer (headline)

The updater has **two** post-copy trigger paths, selected by a per-job mode flag
(`job+4`: 0 or 1). Both were traced to the API call and the exact bytes:

1. **Primary — SCSI vendor command `E4 03`** (mode 1, the progress-dialog flow).
   After the copy, the updater opens the recorder volume `\\.\X:` and sends, via
   `IOCTL_SCSI_PASS_THROUGH` (`0x4d004`):
   - `E4 00` first — CDB `{E4, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00}`,
     data-in, 256 bytes (a status/query read; the first 2 bytes are returned as a WORD).
   - `E4 03` — CDB `{E4, 03, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00}`,
     no data, **300-second timeout**. This is the device-directed command: a 300 s
     timeout is consistent with a device-side flash/reboot operation, and `E4` is in the
     SCSI vendor-specific range — the recorder's own firmware command set (the firmware
     image contains the matching device-side update-control functions
     `TrgtCtrlBeginUpdateRequest` / `TrgtCtrlEnableUpdate` / `TrgtCtrlEndUpdateRequest`).
     Failure of `E4 03` is reported as post-copy error 8; failure of `E4 00` as error 7.
2. **Secondary — safe-removal eject** (mode 0, the synchronous flow). After the copy,
   the updater does `FSCTL_LOCK_VOLUME` / `FSCTL_UNLOCK_VOLUME` (`0x90018` / `0x9001c`)
   on `\\.\X:` to flush, then `CM_Request_Device_EjectA` on the recorder's parent (Vista+)
   or grandparent (XP) devnode. This is the software equivalent of unplugging the cable,
   and matches the UI string: *"When you unplug USB cable, automatically PJ-10 start to
   upgrade firmware."* The recorder starts the upgrade on USB disconnect once the `.bin`
   is in place.

Which mode the firmware (st1) run takes is decided by the mode flag, whose exact setter
was **not** pinned in this session (see §7, open question 1). The replacement updater
should therefore send **both**, in order: copy the `.bin`, send `E4 00` then `E4 03`,
then lock/unlock and eject — mirroring both flows. The live-device experiment that
decides which one matters is in §8.

## Source material

- `~/workspace/dm5-analysis/DM3_5_FWUPDATE_V130.exe` — 49,221,632 bytes, PE32 GUI (Intel
  80386, 4 sections), SHA-256 `4104d0e736eab8a80bbe2e3ca867aff9e59de1d7d7b361a7642b182b0cc7cd8c`.
  Olympus DM-3/DM-5 firmware update v1.30 (Oct 2011; v1.20 → v1.30, DAISY-focused for DM-5).
- Workdir: `~/workspace/agent-trees/run-DM5-A/` (extracted files, `st2_manifest.txt`,
  `ghidra_scripts/`, `decompiled_calls.txt` … `decompiled_calls9.txt`,
  `extract_st2_ini.py`, `extracted_st2/`).
- Ghidra project: `~/workspace/agent-trees/run-DM5-A/ghidra_proj/DM5.gpr` (Ghidra 12.2,
  JDK 25). Program analysed: `st1Updata.exe`, image base `0x400000`. All addresses below
  are absolute (image base `0x400000`); RVA = address − `0x400000`.

## Phase 0 — unpack and inventory (DONE)

The 49 MB file is a self-extracting MFC installer (`WFwUpBase`; classes `CWFwUpBaseApp`,
`CWWizard1Opening`, `CWWizard2SecondUpdate`, `CWWizard3NotUpdate`; PDB path
`c:\takashima\D\NA25022\Win\WFwUpTool\release\EXE\WFwUpBase.pdb`). Its payload is embedded
as Windows resources of custom type `BIN`. **Correction recorded:** resource DataRVA values
are NOT file offsets — file offset = RVA − 0x4000 (`.rsrc` VA 0x51000, raw 0x4d000). The
first extraction was shifted by 0x4000 and was redone correctly.

### Outer EXE inventory (`~/workspace/agent-trees/run-DM5-A/extracted/`)

| Resource | File | Size (bytes) | SHA-256 (prefix) | Type |
|---|---|---|---|---|
| 148 | `st1Updata.exe` | 15,486,976 | `69a67b97f5c5f1ac…` | PE32 GUI — stage-1 updater |
| 149 | `st2Updata.exe` | 32,542,720 | `648cc5d1f54d8fdf…` | PE32 GUI — stage-2 updater |
| 136 | `OlyGloss.dll` | 389,120 | `a88e077eef111023…` | PE32 DLL — string table / localisation (exports `OlyGetString*`, `OlyGlossInit/Exit`, `OlySetStringLangID/Name`) |
| 155 | `DSSCancel.dll` | 139,264 | `f800feacca931be9…` | PE32 DLL — disables Windows AutoPlay (exports `StartAutoPlayCancel`, `StartAutoPlayCancel2`, `StopAutoPlayCancel`, `WriteRegForAutoPlayCancel`) |
| 137 | `FWUPDATE.INI` | 215 | — | `[INFO] MODEL=DM-X`, `[RESOURCE] IdBinSt1UpdataExe=15486976, IdBinSt2UpdataExe=32542720, IdBinGlossariesTxt=29344, IdBinOlyGlossDll=389120, IdBinDSSCancelDll=139264, IdBinWWizard1Jpeg=83695, IdBinWWizard2Jpeg=72859` |
| 139 | `Glossaries.txt` | 29,344 | — | UTF-16 multilingual UI string table |
| 147 | `Wizard1.jpg` | 83,695 | — | 400×232 JPEG, Exif Photoshop CS3 Macintosh, 2010-01-24 |
| 146 | `Wizard2.jpg` | 72,859 | — | 400×232 JPEG, same Exif |

The outer EXE extracts the BIN resources to temp and runs the stage executables via
`CreateProcessW`. The wizard class name `CWWizard2SecondUpdate` implies st2 is the
second stage (st1, the firmware `.bin`, runs first).

### st1 / st2 code identity

st1 and st2 share identical `.text` / `.rdata` / `.data` (311,165 / 76,328 / 28,224 bytes)
and differ only in `.rsrc` — i.e. they are the **same updater program** carrying different
payloads, not two different programs.

### st1 BIN resources (the firmware stage)

| Resource | Content | Size |
|---|---|---|
| 159 | Wizard2.jpg | 72,859 |
| 160 | JPEG (wizard 3) | 56,857 |
| 161 | Wizard1.jpg | 83,695 |
| 165 | DSSCancel.dll | 139,264 |
| 204 | `FwUpDate.ini` | 239 |
| 206 | Glossaries (UTF-16, header `WinVal JPN ENU FRA ESP DEU ITA…`) | 69,100 |
| 207 | OlyGloss.dll | 389,120 |
| 250 | manifest line `251 14242828 t2020_firm.bin` | 60 |
| 251 | firmware image `t2020_firm.bin` | 14,242,828 |

`FwUpDate.ini` (resource 204, **identical in st1 and st2** — verified by extraction from
both, `run-DM5-A/extracted_st2/st2_res204.bin`):
```
[FIRMWARE]
DeviceID=15
Type=FACTORY
Target=FIRM
TargetModel=
Version=1.30
[RESOURCE]
IdBinStringTable=69100
IdBinWizard1Jpeg=83695
IdBinWizard2Jpeg=72859
IdBinWizard3Jpeg=56857
IdBinOlyGlossDll=389120
IdBinDssCancelDll=139264
```

### st2 BIN resources (the filesystem-content stage)

Resource 250 is a UTF-16 manifest of 240 lines (`~/workspace/agent-trees/run-DM5-A/st2_manifest.txt`),
entries `251 206424 alarm\AlarmLoading_e.wav` … `490 1808 omf\vssver.scc`: alarm sounds,
Nuance ASR models (`.ctx`), OMF effect files (`.em1`), `vssver.scc` version files. Resources
251–490 are those ~240 files. The 48-byte entries interleaved in st2 are small binary blobs
(e.g. 266 starts `34 12 01 00 8e 97 52 42…`) — nature not yet pinned.

### Firmware image characterisation (`extracted/st1_firmware.bin`)

- 14,242,828 bytes, SHA-256 `1a47a53e0913efe23b78a89a48d5458b2b98b2b1455f266c55449b5c786410e9`.
- ARM firmware image. First word `77 00 00 eb` = ARM `BL` (reset vector) followed by the
  exception vector table (`BL` instructions at offsets 4, 8, 0xC…; `ldr` sequences;
  `fe ff ff ea` self-loop). So the `0x77` first word is the reset-vector branch offset,
  not a magic number.
- Device-side strings: `D:/system/update/t2020_firm.bin` (the file the updater places),
  `step: mmcDriverFileIf()`, `eMMC UPDATE OK`, `TrgtCtrlBeginUpdateRequest`,
  `TrgtCtrlEnableUpdate`, `TrgtCtrlEndUpdateRequest`, `UPDATE WORD[%d]`, plus T2020_120
  build paths (`D:\work\T2020_120\build\olympus\source\…`). The recorder platform is
  internally "T2020"; the updater's UI strings call the device "PJ-10".
- The firmware runs µITRON/T-Kernel (`tk_cre_mbx`, `tk_snd_mbx`, …) and contains a debug
  console with `USB` and `UPDATE` commands (`UpDate Conrol OPEN/CLOSE`, `UPDATE Execute
  command`, `USB host_detach/host_attach/dev_detach/dev_attach`, `usb vbuslog on/off`).
- USB device descriptors embedded in the firmware (fw+0xc640b0): **VID 0x07B4 (Olympus)**,
  **PID 0x0241** and **PID 0x0240**, bcdDevice 0x0100, iManufacturer 1, iProduct 2,
  iSerialNumber 3, 1 configuration. Two PIDs = two USB modes (to be pinned: which PID is
  mass-storage-only vs composite). Config descriptors nearby: 3-interface config
  (wTotalLength 0xc2) and 5-interface config (0xf2).

## Phase 1 — static analysis of the updater (DONE)

### 1.1 Import evidence (st1, from PE import table)

- **SETUPAPI.dll (8):** `CM_Get_Parent`, `SetupDiDestroyDeviceInfoList`,
  `SetupDiGetDeviceInterfaceDetailA`, `SetupDiEnumDeviceInterfaces`, `SetupDiGetClassDevsA`,
  `SetupDiEnumDeviceInfo`, **`CM_Request_Device_EjectA`**, `CM_Get_DevNode_Registry_PropertyA`.
- **KERNEL32:** **`DeviceIoControl`**, `CopyFileExA`, `GetLogicalDrives`, `GetDriveTypeA`,
  `GetVolumeInformationA`, `GetDiskFreeSpaceExA`, `QueryDosDeviceA`, `CreateFileA`,
  `ReadFile`, `WriteFile`, `GetPrivateProfileStringA/IntA` (reads `FwUpDate.ini`).
- **USER32:** `RegisterDeviceNotificationA` / `UnregisterDeviceNotification`.
- **ADVAPI32:** `OpenProcessToken`, `GetTokenInformation`, `EqualSid`,
  `AllocateAndInitializeSid` (administrator check — see §1.6).
- **No** WinUSB, no libusb, no direct USB imports. The GUIDs are **not** found as byte
  patterns by a raw search, but they ARE present as 16-byte values in `.rdata` (§1.3).

### 1.2 The classes (recovered names)

- `CGetUsbVendorProductId` — USB discovery (drive letter → devnode → VID/PID).
  vftable `0x44dedc`. Constructor `FUN_0040cb40` @ `0x40cb40`; base constructor
  `FUN_0040b9c0` @ `0x40b9c0`.
- `CScsiCommandSpti` — SCSI pass-through on the volume handle (`SPTI` = SCSI
  Pass-Through Interface). vftable `0x44e084` (20 entries, §1.4). Constructor
  `FUN_0040f780` @ `0x40f780`; destructor `FUN_004106a0` @ `0x4106a0`.
- `CScsiCommandIF` — base interface; holds the `DM1_API_MUTEX` handle at `+8`.
  Constructor `FUN_0040f400` @ `0x40f400`; destructor helper `FUN_0040f550` @ `0x40f550`.
- `CScsiCommand` — wrapper; owns the `CScsiCommandSpti*` at `+4`, created only when
  the OS is newer than major version 4 **and** the user is an administrator (§1.6).
  Constructor `FUN_0040f240` @ `0x40f240`; destructor helper `FUN_0040ef40` @ `0x40ef40`.
- `CUpdateFirmwareDeviceID` — owns a `CScsiCommand`. Constructor `FUN_00410ca0` @
  `0x410ca0`; destructor `FUN_00410d40` @ `0x410d40`.
- `CUpdateFirmwarePID`, `CUpdateProgress` (progress dialog, template `0x6a`),
  `CArray<UPDATE_FILE_INFO>` (manifest entries: `{resourceId, size, filename}`,
  0x14-byte stride).
- Wizard classes: `CWizard22NotUpdate`, `CWizard23NotUpdate`, `CWizard3UpdateStart`,
  `CWizard4UpdateEnd`.

Object layout (the two device classes share it): `+0` vftable, `+4` embedded
`OSVERSIONINFOA` (0x94 bytes — so `+8` **is** `dwMajorVersion`, `+0xC` is
`dwMinorVersion`), `+8` (in `CScsiCommandIF`) mutex handle, `+0xC` (in
`CScsiCommandSpti`) volume handle, `+0x98` drive-path CString, `+0x9c` VID (WORD),
`+0x9e` PID (WORD), `+0xa0` USB hub handle.

### 1.3 GUIDs and IOCTLs (decoded, verified against Microsoft/pinvoke.net docs)

`.rdata` GUIDs:

| Address | GUID | Name |
|---|---|---|
| `0x44de98` | `{53f56307-b6bf-11d0-94f2-00a0c91efb8b}` | `GUID_DEVINTERFACE_DISK` |
| `0x44dea8` | `{53f5630d-b6bf-11d0-94f2-00a0c91efb8b}` | `GUID_DEVINTERFACE_VOLUME` |
| `0x44deb8` | `{f18a0e88-c30c-11d0-8815-00a0c906bed8}` | `GUID_DEVINTERFACE_USB_HUB` |
| `0x44dec8` | `{a5dcbf10-6530-11d2-901f-00c04fb951ed}` | `GUID_DEVINTERFACE_USB_DEVICE` |

IOCTLs:

| Value | Name |
|---|---|
| `0x90018` | `FSCTL_LOCK_VOLUME` |
| `0x9001c` | `FSCTL_UNLOCK_VOLUME` |
| `0x4d004` | `IOCTL_SCSI_PASS_THROUGH` |
| `0x4d014` | `IOCTL_SCSI_PASS_THROUGH_DIRECT` |
| `0x220408` | `IOCTL_USB_GET_NODE_INFORMATION` |
| `0x22040c` | `IOCTL_USB_GET_NODE_CONNECTION_INFORMATION` |
| `0x220420` | `IOCTL_USB_GET_NODE_CONNECTION_DRIVERKEY_NAME` |

### 1.4 Device discovery

**Mode 0 — USB hub enumeration** (`FUN_00406d50` @ `0x406d50`, drive scan; `FUN_0040c510`
@ `0x40c510`, per-drive discovery):

1. `GetLogicalDrives()`; for each removable (type 2) or fixed (type 3) drive, construct a
   `CGetUsbVendorProductId` (`FUN_0040cb40`) and read VID (`FUN_0040cc10` @ `0x40cc10`)
   and PID (`FUN_0040ccc0` @ `0x40ccc0`). Match: **VID `== 0x07B4` (Olympus)** and
   PID `==` the job's expected PID (`job+8`). On match, store the drive-letter string.
2. Per drive (`FUN_0040c510`): `GetDriveTypeA` must be 2 (`DRIVE_REMOVABLE`).
   `FUN_0040bab0` maps the drive letter to a devnode via the VOLUME GUID
   (`QueryDosDeviceA` + enumerate volume interfaces, case-insensitive compare).
3. Devnode resolution branches on **`dwMajorVersion` (`this+8`)**: `< 6` (Win2000/XP/2003)
   → `FUN_0040b770` (`CM_Get_Parent` twice = grandparent devnode); `>= 6` (Vista and
   later, including Win10/11) → `FUN_0040c160` (enumerate DISK GUID interfaces,
   substring-match the drive string, then `CM_Get_Parent` = parent devnode). Both routes
   land on the USB-storage (USBSTOR) devnode.
4. `FUN_0040ba20`: `CM_Get_DevNode_Registry_PropertyA(devnode, property 10 = CM_DRP_DRIVER)`
   → the devnode's driver registry key name.
5. `FUN_0040bdc0`: `CM_Get_Parent` of the devnode, enumerate USB_HUB interfaces to find
   the hub whose DevInst is that parent → the hub's device-interface path.
6. `FUN_0040b8f0`: `CreateFileA(hub path, GENERIC_READ|WRITE, share 3, OPEN_EXISTING)` →
   hub handle at `+0xa0`.
7. `FUN_0040b7c0`: `IOCTL_USB_GET_NODE_INFORMATION` on the hub (port count). For each
   port: `FUN_0040b810` (`IOCTL_USB_GET_NODE_CONNECTION_INFORMATION`; copies the 18-byte
   `USB_DEVICE_DESCRIPTOR` into the caller's struct) then `FUN_0040bfd0`
   (`IOCTL_USB_GET_NODE_CONNECTION_DRIVERKEY_NAME`; two-call pattern — first call with a
   10-byte buffer reads `ActualLength`, second call gets the full driver-key name).
   If the port's driver-key name equals the devnode's driver key (`__mbscmp`), store that
   port's `idVendor`/`idProduct` at `+0x9c`/`+0x9e` and stop.

So **VID/PID come from the USB hub enumeration (device descriptor), matched by driver
key name — NOT from the SCSI commands.**

**Mode 1 — SCSI iterate** (`FUN_00405120` @ `0x405120`, called from the device-detection
function `FUN_004072a0` @ `0x4072a0` when `job+4 == 1`; dispatcher `FUN_0040efb0` @
`0x40efb0` → vtable `+0x0C` `FUN_00410700` @ `0x410700` → vtable `+0x10` `FUN_0040f860`
@ `0x40f860` → `FUN_0040f630` @ `0x40f630`, per removable drive):

- Open the volume (`vtable+4`), send **SCSI INQUIRY** (`0x12`, 256 bytes, `vtable+0x18`),
  check the vendor string starts with **`"OLYMPUS"`** (`__mbscoll` against the string at
  `0x44e06c`), then send **`E0 BE 00 40`** (`vtable+0x1C`, 4-byte read), close the handle
  (`vtable+8`). This is the SCSI-based recorder identification, used when the USB-hub
  enumeration path is not the selected mode.

### 1.5 The SCSI vendor-command family (`CScsiCommandSpti` vftable, `0x44e084`)

All commands go to the volume handle `+0xC` (`\\.\X:`), retry up to 10 times with
`Sleep(10)`, and check `*(this+0xC) != 0` first. The open (`FUN_0040f7a0` @ `0x40f7a0`)
builds `\\.\X:` from the pieces at `0x44e074` (`\\.\`) / `0x44e078` (`:`) / drive
index + `'A'`, first acquires the global mutex **`DM1_API_MUTEX`** (`FUN_0040f410` @
`0x40f410`, retries up to ~10 s), then `CreateFileA(path, GENERIC_READ|WRITE, share 3,
OPEN_EXISTING)`.

| vtable slot | Function | IOCTL | CDB (opcode, sub, …) | Direction / length | Notes |
|---|---|---|---|---|---|
| `+0x18` | `FUN_0040f890` @ `0x40f890` | `0x4d004` | **0x12** (INQUIRY), alloc 0xFF | IN, 256 B | Standard INQUIRY; first 32 bytes to caller |
| `+0x1C` | `FUN_0040f9c0` @ `0x40f9c0` | `0x4d004` | **0xE0, 0xBE, 0x00, 0x40** | IN, 256 B | First 4 bytes, byte-swapped |
| `+0x20` | `FUN_004107d0` @ `0x4107d0` | `0x4d004` | **0xE0, 0x02, 0x00, 0x12** | IN, 256 B | 16 bytes as two 8-char strings |
| `+0x24` | `FUN_00410990` @ `0x410990` | `0x4d004` | **0xE0, 0x00, 0x00, 0x08** | IN, 256 B | First 8 bytes into a CString |
| `+0x28` | `FUN_0040faf0` @ `0x40faf0` | `0x4d004` | **0xE0, 0x12, 0x00, 0x08** | IN, 256 B | First 8 bytes, then byte rearrangement |
| `+0x2C` | `FUN_0040fc20` @ `0x40fc20` | `0x4d004` | **0xE4, 0x00**, BE32(p2), BE32(p3), 0, p4 | IN, 256 B | First 2 bytes (WORD), byte-swapped |
| `+0x30` | `FUN_0040fd90` @ `0x40fd90` | `0x4d004` | **0xE4, 0x01**, 0…, p2 in Cdb[11] | IN, 256 B | Timeout 5 s; first 4 bytes if ScsiStatus==0 |
| `+0x34` | `FUN_0040fed0` @ `0x40fed0` | `0x4d014` (DIRECT) | **0xE4, 0x02**, p3 LE32, p4 in Cdb[9] | OUT, len=p3 | Timeout 2 s |
| `+0x38` | `FUN_0040fff0` @ `0x40fff0` | `0x4d004` | **0xE4, 0x03**, 0…, p2 in Cdb[11] | UNSPECIFIED, len 0 | **Timeout 300 s** — see §1.7 |
| `+0x3C` | `FUN_00410100` @ `0x410100` | `0x4d004` | **0xE4, 0x04**, BE32(p2), BE32(p3), 0, p4 | UNSPECIFIED, len 0 | Timeout 2 s |
| `+0x40` | `FUN_00410240` @ `0x410240` | `0x4d014` (DIRECT) | **0xE4, 0x05**, BE32(p3), p4 in Cdb[9] | IN, len=p3 | Timeout 2 s |
| `+0x44` | `FUN_00410360` @ `0x410360` | `0x4d004` | **0xE4, 0x06**, 0…, p2 in Cdb[11] | UNSPECIFIED, len 0 | Timeout 20 s |
| `+0x48` | `FUN_00410470` @ `0x410470` | `0x4d014` (DIRECT) | **0xE2, 0x02**, all else 0 | OUT, len 0 | Timeout 2 s; pure command, no data |
| `+0x4C` | `FUN_00410570` @ `0x410570` | `0x4d004` | **0xE0, 0x01, 0x08, 0x00** | IN, 256 B | First 8 bytes, then 16-bit byte-swap |

The `0xE0`/`0xE2`/`0xE4` opcodes are in the SCSI vendor-specific range (`0xC0–0xFF`).
The `E0` reads return 8-byte ASCII fields (serial/model/version-like); the `E4` family
takes big-endian 32-bit parameters. Their device-side semantics need the firmware's
SCSI command handler and are **not** pinned from the Windows side alone (open question 4).

**Which of these are actually called** (dispatcher scan — every `JMP reg` preceded by a
vtable-slot load, plus direct vtable dereferences inside `FUN_0040f630`):

- Called through dispatchers: `+0x04` open (`FUN_0040ef70` @ `0x40ef70`), `+0x08` close
  (`FUN_0040ef90` @ `0x40ef90`), `+0x0C` iterate (`FUN_0040efb0`), `+0x14` compare
  (`FUN_0040efd0` @ `0x40efd0`), **`+0x2C` E4 00 (`FUN_0040eff0` @ `0x40eff0`)**,
  **`+0x38` E4 03 (`FUN_0040f010` @ `0x40f010`)**.
- Called directly inside `FUN_0040f630` (the per-drive check): `+0x18` INQUIRY and
  `+0x1C` E0 BE.
- **Never called from any code path found:** `E0 00`, `E0 01`, `E0 02`, `E0 12`,
  `E4 01`, `E4 02`, `E4 04`, `E4 05`, `E4 06`, `E2 02` — dead code in this build
  (present in the vtable, no dispatcher and no caller).

### 1.6 The upload path

- Manifest extraction — `FUN_0040e9a0` @ `0x40e9a0`: `FindResourceA(NULL, 250, "BIN")`,
  parses it with `FUN_0040e660` @ `0x40e660` (UTF-16 lines `<resourceId> <size>
  <relative-path>`, BOM skipped) into a `CArray<UPDATE_FILE_INFO>`; per entry verifies
  `SizeofResource == manifest size`, loads the resource, builds the destination path,
  creates directories (`FUN_0040d100`, `CreateDirectoryA` per path component),
  `CreateFileA(dest, GENERIC_WRITE, 0, CREATE_ALWAYS, 0x100)` + `WriteFile`.
- Copy loops — `FUN_00411130` @ `0x411130` (mode-1 thread) and `FUN_00412160` @
  `0x412160` (mode-0 synchronous): per file, `FUN_004110a0` (path building),
  `FUN_00410ed0` / `FUN_00411a70` (`CopyFileExA` wrappers; destination pre-built by
  `FUN_0040d100`), `Sleep(200)` between files, free-space check first
  (`FUN_00410fc0` / `FUN_004118d0`, `GetDiskFreeSpaceExA`). The firmware file lands on
  the recorder as `t2020_firm.bin` under the `\System\Update\` path (updater string
  `\System\Update\`; device-side string `D:/system/update/t2020_firm.bin`). The exact
  base-directory assembly per flow was not pinned to a single line (open question 5).
- `FUN_0040d790` extracts BIN resource 204 (`FwUpDate.ini`) to a file; `FUN_0040d8f0`
  verifies the INI's `[RESOURCE]` sizes against the BIN resources and extracts the
  string table / `OlyGloss.dll` / `DSSCancel.dll`.

### 1.7 THE TRIGGER — post-copy sequence, mode 1 (`FUN_00411130`, from `0x411602`)

Decoded from the disassembly (the decompiler loses the arguments to the indirect
vtable calls; the disassembly shows them):

```
Sleep(2200)                                  ; after the copy loop
PostMessageA(hwnd, 0x465, 2, 0); Sleep(200)  ; progress: "verifying"
open \\.\X:   ; drive index = drive letter - 'A'
              ; FUN_0040ef70 -> vtable+4 FUN_0040f7a0
              ; (DM1_API_MUTEX first; CreateFileA GENERIC_READ|WRITE, share 3)
              ; failure -> post-copy error 7
E4 00         ; FUN_00410d60 -> FUN_0040eff0 -> vtable+0x2c FUN_0040fc20
              ;   CDB = {E4, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00}
              ;   (all four parameters 0; see disassembly 0x411672-0x411685:
              ;    PUSH &success_flag; PUSH &out_word; PUSH 0; PUSH 0; PUSH 0;
              ;    PUSH drive_index)
              ;   IOCTL_SCSI_PASS_THROUGH (0x4d004), DataIn=1 (IN), 256 bytes,
              ;   first 2 bytes -> WORD (byte-swapped)
              ;   then GetVolumeInformationA("X:\") up to 3x, breaking on
              ;   ERROR_NOT_READY (0x15) / ERROR_INVALID_PARAMETER (0x57)
              ;   failure -> post-copy error 7
Sleep(2000)
E4 03         ; FUN_00410e50 -> FUN_0040f010 -> vtable+0x38 FUN_0040fff0
              ;   argument pushed by FUN_00411130 at 0x4116a7: PUSH 0
              ;   (FUN_00410e50 is just `ADD ECX,0x8; JMP FUN_0040f010`;
              ;    FUN_0040f010 does `RET 0x4`, so the pushed 0 passes through
              ;    as FUN_0040fff0's param_2 -> Cdb[11] = 0)
              ;   CDB = {E4, 03, 00, 00, 00, 00, 00, 00, 00, 00, 00, 00,
              ;          00, 00, 00, 00}
              ;   SCSI_PASS_THROUGH: Length=0x2C, CdbLength=12, SenseInfoLength=24,
              ;   DataIn=2 (UNSPECIFIED), DataTransferLength=0, TimeOutValue=300 s,
              ;   DataBufferOffset=0x50, SenseInfoOffset=0x30, no data buffer.
              ;   Retried up to 10x (Sleep 10) on DeviceIoControl failure.
              ;   Return value (DeviceIoControl BOOL) is checked by FUN_00411130:
              ;   0 -> post-copy error 8; nonzero -> success.
Sleep(2000)
close handle  ; FUN_0040ef90 -> vtable+8 FUN_0040f840
PostMessageA(hwnd, 0x465, 4, 0)              ; "copy complete" (on success)
```

Call chain for the trigger: wizard `FUN_00407180` (mode 1) → `FUN_00406770` @ `0x406770`
→ `CUpdateProgress` dialog `DoModal` (`FUN_004250a9`) → `OnInitDialog` (`FUN_004137a0` @
`0x4137a0`, if `+0xa8 != 0`) → `CreateThread(FUN_00413770)` → `FUN_00413770` @ `0x413770`
→ `FUN_004135e0` @ `0x4135e0` (extract manifest, then `FUN_00411130`) → the sequence
above. `FUN_004135e0` stores the result at `dialog+0x98`; `FUN_00406770` reads it
(`FUN_00412930` @ `0x412930`) and, on success, starts a second thread at `0x403900`
which loads `HOTPLUG.DLL` and creates its dialog resource `#330` — but only when the
OS-generation WORD (`+0x1b8`) is 1 (WinMe) or 2 (Win2000); on XP and later it returns
immediately (a legacy no-op on modern Windows).

### 1.8 THE TRIGGER — post-copy sequence, mode 0 (`FUN_00406450` @ `0x406450`)

Called from the wizard handler `FUN_00407180` when `job+4 == 0` (disassembly `0x4071e3`:
`MOV EAX,[EAX+4]; TEST EAX,EAX; JNZ mode-1; CALL FUN_00406450`):

1. `FUN_00411cc0` @ `0x411cc0` — construct `CUpdateFirmwarePID` (GetVersionExA → Win9x
   flag at `+0x14`: 0 on Win98/Me, 1 otherwise).
2. `FUN_0040e9a0` — extract the manifest (resource 250).
3. `FUN_00412160` — copy loop (plain `CopyFileExA`, no SCSI calls).
4. `FUN_00403db0` @ `0x403db0` — lock/flush: builds `\\.\X:`, `CreateFileA`
   (GENERIC_READ|WRITE, share 3, OPEN_EXISTING). **If the open fails, returns 0
   immediately (no-op success).** Otherwise loops up to 20× (`Sleep(500)`):
   `DeviceIoControl(handle, FSCTL_LOCK_VOLUME 0x90018, …)`; on success immediately
   `DeviceIoControl(handle, FSCTL_UNLOCK_VOLUME 0x9001c, …)` and breaks. **Return
   polarity, settled by disassembly: 0 = OK to proceed (lock+unlock completed, or the
   volume couldn't be opened at all); 1 = failure (volume stayed locked/busy).**
   Disassembly confirmation at `0x40669e`: `CALL FUN_00403db0; XOR ECX,ECX; TEST EAX,EAX;
   SETZ CL; … JZ 0x4066f0` — the eject path is taken only when the lock returns 0;
   nonzero jumps to the error message box (`AfxMessageBox`, "the file on the Recorder
   is being used by another application").
5. `FUN_0040c0e0` @ `0x40c0e0` — construct a fresh `CGetUsbVendorProductId` for the
   eject phase (drive path from the wizard's stored string); `FUN_0040c9b0` @ `0x40c9b0`
   — eject: `GetDriveTypeA` must be 2, `FUN_0040bab0` (drive → devnode), then the
   `dwMajorVersion` branch (`< 6` → `FUN_0040b770` grandparent; `>= 6` →
   `FUN_0040c160` DISK-GUID parent), then **`CM_Request_Device_EjectA(devInst, 0)`**
   (veto type 0, no veto-name buffer). Returns 1 if `CR_SUCCESS` (0), else 0.
   Disassembly at `0x4066d4`: `CALL FUN_0040c9b0; … TEST EDI,EDI; JNZ 0x406700` —
   nonzero (success) jumps to the success exit.
6. `FUN_0040b8b0` @ `0x40b8b0` — destroy the device object (closes the hub handle).
7. `FUN_004126b0` @ `0x4126b0` — cleanup on failure: deletes the destination files
   (`CFile::GetStatus` + `Remove` per manifest entry).

### 1.9 The mode flag and the two flows

The mode is the `+4` field of the update-job struct returned by `FUN_00403a90` @
`0x403a90` (disassembly: `if (*(ECX+0x190) > 0) return **(ECX+0x18c)` — a jobs array
at `+0x18c` with count at `+0x190` on the wizard-page object; the job's `+8` is the
expected PID used by the drive scan). It is read in exactly two places:

- `FUN_004072a0` (device detection, called at wizard startup from `FUN_00407c70` and
  from `FUN_00407420`): mode 0 → `FUN_00406d50` (USB-hub drive scan); mode 1 →
  `FUN_00405120` (SCSI iterate detection); other → return 0.
- `FUN_00407180` (wizard "Next" handler; referenced as data from the message map in
  `FUN_004076f0`): mode 0 → `FUN_00406450` (copy + lock + eject); mode 1 →
  `FUN_00406770` (progress dialog + copy thread + `E4 00` + `E4 03`).

So the mode selects a *matched pair* (detection method + trigger method). The job's
`+8` (expected PID) and `+4` (mode) are set during wizard/device setup; the exact
setter was not pinned (open question 1). The two firmware USB PIDs (`0x0240`/`0x0241`)
are the natural discriminator: one PID is the mass-storage mode the mode-0 path
detects, the other is the mode the mode-1 SCSI path addresses.

### 1.10 Command-line switches (parsed at startup)

`FUN_00401270` @ `0x401270` and `FUN_00401320` @ `0x401320`, both called from the app's
`InitInstance` (`FUN_00401a90` @ `0x401a90`); they iterate `argv` (`argc` at
`0x4651a0`, `argv` at `0x4651a4`) with case-insensitive compares:

| Switch | Effect |
|---|---|
| `-dm` | app `+0x14c` = 1 |
| `-silent` | app `+0x150` = 1 (silent mode — no wizard UI) |
| `-drive:X` | app `+0x154` = last character of the argument (the drive letter; note the code compares only the first 3 characters `"-dr"`) |
| `-nc1` | app `+0x164` = 1, `+0x160` = 1 |
| `-nc2` | app `+0x164` = 2, `+0x160` = 1 |

`-nc1`/`-nc2` are the flags the outer EXE passes to the stages (its UTF-16 strings
contain ` -nc1` and ` -nc2`); `+0x164` is the stage number (1 or 2) and `+0x160`
means "a `-nc` flag was given" — most plausibly "no confirmation" (skip confirmation
pages when launched by the outer wrapper). st1 (firmware `.bin`) is stage 1, st2
(content) is stage 2 (`CWWizard2SecondUpdate`). The switches are **not** the mode
flag (§1.9) — they live on the app object, the mode lives on the wizard job struct.

### 1.11 Single-instance and admin gates

- `FUN_004011f0` @ `0x4011f0`: creates the single-instance mutexes
  **`OLYMPUS-DICTATION`** (app `+0x138`) and **`TRANSCRIPTION_MUTEX`** (app `+0x140`);
  if either already exists (`GetLastError() == 0xB7`), the handle is closed and the
  field zeroed (another instance is running).
- `FUN_0040f410` (`DM1_API_MUTEX`): guards the SPTI device API — acquired before
  opening the volume handle, retrying `Sleep(100)` up to ~10 s; the handle is stored
  at `CScsiCommandIF+8` and closed by `FUN_0040f470` @ `0x40f470`.

### 1.12 String evidence for the trigger (now traced in code)

- *"Complete PJ-10 firmware transferring.\n\nWhen you unplug USB cable, automatically
  PJ-10 start to upgrade firmware. \n\nYou can confirm version information on the
  [menu]."* — the mode-0 eject path: the eject is the software unplug.
- *"%s upgrade is completed successfully. \n\nUnplug %s from the PC."*
- *"Cannot start to update. \nOnce unplug the device, please try to update again."*
- *"The system restart is required to update the firmware."* / *"The system restart is
  required to start the update."* — a system restart is sometimes required (see §2).
- *"…the file on the Recorder is being used by another application…"* — the
  `FUN_00403db0` lock-failure message box (mode 0).
- *"…start the DSS Player / Olympus Sonority to start the Firmware Update."* — the
  updater is launched from DSS Player/Sonority.
- Device family strings: `OLYMPUS DVR DM-1`, `OLYMPUS DVR DM SERIES`, `OLYMPUS DVR PUMA`.
- Corroboration from OM SYSTEM support (web, 2026-11-26): the "Manual Firmware Update
  Procedure" article (`audiosupport.omsystem.com/en/portable-dictation/1117-manual-firmware-update-procedure/`,
  published 2020-03-05, updated 2023-08-11) describes the manual equivalent for the DVR
  family: connect the recorder, browse to the internal memory's hidden **System** folder,
  copy the `.bin` file there. This matches the updater's behaviour (file copy to
  `\System\Update\` / `D:/system/update/t2020_firm.bin`). The article body is an
  accordion and the fetched copy did not expand the step text; its table lists newer
  DS-series models (DS-9500, DS-9000, DS-2600, DS-7000, DS-3500), not DM-3/DM-5.

### 1.13 What the "driver for the firmware update" is

There is **no vendor driver** in the update path — no driver INF among the extracted
files, no kernel driver loaded by the updater, no WinUSB/libusb. The "driver" in the
error string (*"…the driver for the firmware update is not correctly installed."*) is
the recorder's standard USB mass-storage driver stack: the discovery code
(`FUN_0040c510`) matches the recorder by its **driver registry key name**
(`CM_DRP_DRIVER`, property 10) against the hub port's driver key. If that match fails
(the device enumerated under a different driver, or the hub enumeration can't find the
port), VID/PID stay 0 and the drive scan never finds the recorder — which is exactly
when that error is shown. On recent Windows the USB stack (xHCI/USB 3, composite
enumeration, different class drivers) is the most likely place for that match to break.
This is grounded in the code; the exact error-string trigger condition was not traced
to a single call site (open question 6).

## 2 — Why it fails on recent Windows (grounded in the code)

The failure Robbie reports — the file lands on the recorder but the recorder never
reboots into update mode — is consistent with the **trigger** never firing while the
copy still succeeds. The code gives five concrete mechanisms, in rough order of
likelihood:

1. **The administrator gate silently disables the whole SCSI path (strongest).**
   `FUN_0040f240` creates the `CScsiCommandSpti` object **only if** `dwMajorVersion > 4`
   **and** `FUN_0040f0c0` passes. `FUN_0040f0c0` @ `0x40f0c0` is an explicit admin check:
   `OpenProcessToken` + `GetTokenInformation(TokenGroups)` + `AllocateAndInitializeSid`
   for **S-1-5-32-544 (BUILTIN\Administrators)** + `EqualSid` over the token groups.
   If the check fails, `CScsiCommand+4` stays 0 and **every** SCSI dispatcher
   (`FUN_0040ef70`/`FUN_0040ef90`/`FUN_0040efb0`/`FUN_0040efd0`/`FUN_0040eff0`/`FUN_0040f010`)
   returns early (0 / 0xFFFF) — `E4 00` and `E4 03` are silently never sent, with no
   error shown. On Windows 10/11 with UAC, running the updater without "Run as
   administrator" (or from a non-admin account, or via a launcher that strips the
   token) hits exactly this: the `.bin` copies fine (plain `CopyFileExA` needs no
   privilege) but the trigger never fires. The UI string about "administrator authority"
   is the same check surfacing at launch (`FUN_00401060` in the wizard ctor).
2. **`FSCTL_LOCK_VOLUME` fails on a busy modern volume (mode 0).** `FUN_00403db0`
   retries the lock 20× over 10 s, then fails (return 1) and the eject never runs.
   On Windows 10/11 the volume is far more likely to be held open than on XP — Explorer
   (thumbnail/shell handlers), Windows Search indexing, antivirus, and the "Quick removal"
   policy era all keep handles on removable volumes. The updater then shows the
   "file … is being used by another application" box and stops.
3. **`CM_Request_Device_EjectA` against a changed device stack (mode 0).** The
   eject target is resolved by walking the devnode tree with an XP/Vista-era assumption
   (volume → disk → USBSTOR, §1.4 step 3). Windows 8/10/11 changed the storage stack
   (filter drivers, the `STORPORT`/class driver layering, USB 3.0 xHCI hubs): the
   parent devnode found by the DISK-GUID walk may no longer be the ejectable USBSTOR
   node, or the eject may be vetoed by a filter driver that didn't exist in 2011.
   (This is a mechanism grounded in the code's assumptions, not a traced failure —
   the eject call itself is unchanged in the API.)
4. **USB hub enumeration / driver-key matching breaks (both modes).** Discovery
   depends on `IOCTL_USB_GET_NODE_CONNECTION_DRIVERKEY_NAME` and on matching the
   devnode's `CM_DRP_DRIVER` key against the hub port's driver key. On modern Windows
   the recorder may enumerate under a different driver (generic USB mass-storage vs the
   Olympus driver, USB 3.0 hub vs USB 2.0 hub), so the match fails, VID/PID stay 0,
   and the drive scan never finds the recorder — the "driver … is not correctly
   installed" error. (Same caveat as 3: the dependency is traced, the specific modern
   break is inferred from the stack change.)
5. **`GetVersionExA` lies on Windows 8.1+ without a manifest — but does NOT break
   the branch.** `GetVersionExA` returns 6.2 unless the EXE has a compatibility
   manifest; the updater has none (2011 binary). The `dwMajorVersion < 6` branch is
   therefore stable on Win10/11 (6 or 10, both `>= 6` → the Vista+ parent-devnode
   route), and the OS-generation WORD (`+0x1b8`: 5 = Vista+, capped) likewise takes
   the Vista+ path. So the version checks are **not** the failure cause by themselves —
   recorded here so they are not mis-diagnosed. The one version-dependent behaviour
   that *does* change on modern Windows is the `HOTPLUG.DLL` dialog thread (`0x403900`,
   WinMe/2000 only) — a no-op on XP+, so harmless.
6. **AutoPlay interference (`DSSCancel.dll`).** On XP+, the wizard loads `DSSCancel.dll`
   and calls `StartAutoPlayCancel2` (from `FUN_0040a920` / `FUN_00407c70`, gated on the
   OS-generation WORD `> 2`) to suppress AutoPlay while the update runs. If that
   registry-based suppression fails or behaves differently on Win10/11, AutoPlay can
   pop up / open the volume and hold it — feeding mechanism 2. (Secondary; the
   `DSSCancel.dll` exports are `StartAutoPlayCancel(2)`, `StopAutoPlayCancel`,
   `WriteRegForAutoPlayCancel`.)

Not a cause: the file copy itself (`CopyFileExA` to a mounted removable volume) uses
no deprecated API and works on modern Windows — which is why the `.bin` lands but the
update never starts.

## 3 — Phase 2: replacement-updater sketch

### 3.1 Linux

1. **Discover.** `lsusb` / udev: look for VID `0x07B4`, PID `0x0240` or `0x0241`.
   Determine which PID is the mass-storage mode (open question 2 — see §8: the one
   that appears as a USB mass-storage device / block device is the target). Find the
   block device (`/dev/sdX`, via `/sys/bus/usb/devices/…/host*/target*/block/` or
   `lsblk`) and its partition. A udev rule can pin a stable symlink and set permissions
   so the updater runs unprivileged.
2. **Mount.** Mount the volume (FAT — the recorder's internal memory is FAT32) at e.g.
   `/mnt/dm5`. The hidden `System` folder must be addressed explicitly
   (`/mnt/dm5/System/Update/t2020_firm.bin` — confirm the exact case on the mounted
   volume; the device-side string is `D:/system/update/t2020_firm.bin` and the updater
   string is `\System\Update\`).
3. **Place the file.** Copy `t2020_firm.bin` (14,242,828 bytes, SHA-256
   `1a47a53e0913efe23b78a89a48d5458b2b98b2b1455f266c55449b5c786410e9`, from
   `run-DM5-A/extracted/st1_firmware.bin`) to the destination; `fsync` + `sync`.
   Verify by size and SHA-256 read-back.
4. **Trigger — SCSI vendor commands (primary).** Send on the *block device*
   (`/dev/sdX`, not the partition — the original sends to the volume handle
   `\\.\X:`, i.e. the partition's volume; on Linux the SG_IO pass-through goes to
   the whole disk device; if the device rejects it on the disk node, try the
   partition node):
   - `E4 00`: `sg_raw /dev/sdX E4 00 00 00 00 00 00 00 00 00 00 00 --in=256`
     (12-byte CDB, all zero after the opcode; expect 256 bytes back, first 2 bytes
     are a WORD). Equivalent SG_IO: `dxfer_direction=SG_DXFER_FROM_DEV`,
     `dxfer_len=256`, `timeout=2000` ms (the original sets `TimeOutValue=2` s
     explicitly in the `SCSI_PASS_THROUGH` struct).
   - `E4 03`: `sg_raw /dev/sdX E4 03 00 00 00 00 00 00 00 00 00 00 00 --timeout=300`
     (12-byte CDB, Cdb[11]=0, no data, 300 s timeout — `sg_raw --timeout` is in
     seconds; the original's `TimeOutValue=300` is seconds). Wait for completion;
     success = the command completes without error (the original checks the
     `DeviceIoControl` BOOL). **Unproven:** whether the device accepts these CDBs
     over the Linux USB-storage (BOT/UAS) path the same way it does over Windows'
     SPTI — the CDBs are standard 12-byte SCSI, so they should pass through, but
     UAS vs BOT handling of vendor opcodes is the risk. If `sg_raw` fails, try a
     minimal C program with `SG_IO` directly (same CDBs), and if that fails, try
     the partition node instead of the disk node.
   - Sleep 2 s between `E4 00` and `E4 03`, and 2 s after `E4 03` (mirroring the
     original's `Sleep(2000)`s).
5. **Trigger — eject (secondary, do after the SCSI commands).** `sync`, unmount the
   volume, then `eject /dev/sdX` (or `sg_start --eject /dev/sdX`, or
   `udisksctl power-off -b /dev/sdX`) to simulate the cable unplug. The original does
   `FSCTL_LOCK_VOLUME`/`UNLOCK_VOLUME` first (flush) — on Linux the unmount + `sync`
   is the equivalent.
6. **Verify each step.** (a) After the copy: SHA-256 read-back matches. (b) After
   `E4 00`: 256 bytes returned, no SCSI error (check sense data). (c) After `E4 03`:
   the device should disappear from the USB bus and/or re-enumerate (watch `dmesg` /
   `udevadm monitor`); the recorder's screen should show the update starting.
   (d) After eject: the device is gone from `lsusb`. If the recorder does not start
   the update after `E4 03` alone, the eject step is the fallback; if it starts after
   `E4 03` alone, the eject is unnecessary (and the mode-0 path was the wrong one
   for this device state).

### 3.2 Recent Windows (if a Windows replacement is wanted instead)

Same sequence, with the Windows APIs the original used — but without the traps:

1. Discover by VID/PID via SetupDi with `GUID_DEVINTERFACE_DISK` / `VOLUME`, as the
   original does (§1.4) — but do **not** depend on the driver-key match; fall back to
   matching the INQUIRY vendor string `"OLYMPUS"` via SPTI if the hub enumeration
   finds nothing.
2. Copy with `CopyFileEx` to `<drive>:\System\Update\t2020_firm.bin`; flush.
3. **Run elevated** (embed a manifest requesting `requireAdministrator`, or check
   with `CheckTokenMembership` for S-1-5-32-544 and refuse to proceed unelevated —
   this is the single most important fix vs the original, §2 item 1). Add a
   compatibility manifest declaring Windows 10/11 support so `GetVersionEx` returns
   the true version (the original's branch is stable either way, but a manifest is
   correct practice).
4. Send `E4 00` then `E4 03` with `DeviceIoControl(IOCTL_SCSI_PASS_THROUGH)` on the
   `\\.\X:` volume handle, using the exact `SCSI_PASS_THROUGH` layouts from §1.7
   (Length `0x2C`, CdbLength 12, SenseInfoLength 24, DataIn 2 for `E4 03`,
   TimeOutValue 300 for `E4 03`).
5. Then `FSCTL_LOCK_VOLUME` / `FSCTL_UNLOCK_VOLUME` and `CM_Request_Device_EjectA`
   on the parent devnode — but close any Explorer/antivirus handles first if the lock
   fails, and report the lock failure explicitly instead of silently stopping.
6. Verify as in §3.1 step 6 (watch for the device disappearing/re-enumerating in
   Device Manager / the recorder's screen).

### 3.3 What is unproven (flagged)

- Whether `E4 03` alone (without the eject) starts the update, or the eject alone
  does — the two flows are selected by the unpinned mode flag (§1.9). The sketch
  sends both, in the original's order within each flow.
- The device-side meaning of `E4 00`/`E4 03` (which of the firmware's
  `TrgtCtrlBeginUpdateRequest` / `TrgtCtrlEnableUpdate` / `TrgtCtrlEndUpdateRequest`
  each maps to) — needs the firmware's SCSI handler (next probe, §8).
- Whether the Linux USB-storage path passes 12-byte vendor CDBs unchanged (BOT vs
  UAS). Test with `sg_raw` and read the sense data.
- The exact destination base directory on the mounted volume (case and whether the
  `System` folder is hidden in a way that matters on Linux).

## 4 — Decompilation index (checkable)

Ghidra project `run-DM5-A/ghidra_proj/DM5.gpr`, program `st1Updata.exe`. Decompilation
dumps: `run-DM5-A/decompiled_calls.txt` (SCSI family, `FUN_0040fff0` etc.),
`decompiled_calls2.txt` (upload loops, manifest, drive scan), `decompiled_calls3.txt`
(lock/eject/orchestrator/helpers), `decompiled_calls4.txt` (vtable slots, base ctor,
call sites in `FUN_00406450`), `decompiled_calls5.txt` (drive-check, thread proc,
`CUpdateFirmwarePID` ctor), `decompiled_calls6.txt` (post-copy disassembly, vtable dump,
dispatcher scan), `decompiled_calls7.txt` (thread proc `0x403900`, admin check,
wizard ctors), `decompiled_calls8.txt` (command-line switches), `decompiled_calls9.txt`
(mode dispatch disassembly). Java GhidraScripts: `run-DM5-A/ghidra_scripts/DumpCalls*.java`
(copies also in the Ghidra install's `Ghidra/Features/Base/ghidra_scripts/`).

Key functions (absolute addresses):

| Function | Address | Role |
|---|---|---|
| `FUN_0040cb40` | `0x40cb40` | `CGetUsbVendorProductId` ctor |
| `FUN_0040b9c0` | `0x40b9c0` | base ctor (OSVERSIONINFOA at `+4`, VID/PID zeroed) |
| `FUN_0040c510` | `0x40c510` | USB-hub discovery (VID/PID) |
| `FUN_00406d50` | `0x406d50` | drive scan (VID `0x7b4` + PID match) |
| `FUN_0040f780` | `0x40f780` | `CScsiCommandSpti` ctor (vftable `0x44e084`) |
| `FUN_0040f240` | `0x40f240` | `CScsiCommand` ctor (admin-gated SPTI creation) |
| `FUN_0040f0c0` | `0x40f0c0` | administrator check (SID S-1-5-32-544) |
| `FUN_0040f7a0` | `0x40f7a0` | open volume handle `\\.\X:` |
| `FUN_0040f410` | `0x40f410` | acquire `DM1_API_MUTEX` |
| `FUN_0040fc20` | `0x40fc20` | `E4 00` (vtable `+0x2C`) |
| `FUN_0040fff0` | `0x40fff0` | `E4 03` (vtable `+0x38`, 300 s) |
| `FUN_0040f890` | `0x40f890` | INQUIRY (vtable `+0x18`) |
| `FUN_0040f9c0` | `0x40f9c0` | `E0 BE 00 40` (vtable `+0x1C`) |
| `FUN_0040f630` | `0x40f630` | per-drive SCSI check ("OLYMPUS" + E0 BE) |
| `FUN_00410700` | `0x410700` | iterate removable drives (vtable `+0x0C`) |
| `FUN_0040e9a0` | `0x40e9a0` | manifest extractor (resource 250) |
| `FUN_00411130` | `0x411130` | copy loop, mode 1 (post-copy `E4 00` + `E4 03`) |
| `FUN_00412160` | `0x412160` | copy loop, mode 0 (no SCSI) |
| `FUN_00410d60` | `0x410d60` | `E4 00` + `GetVolumeInformationA` loop |
| `FUN_00410e50` | `0x410e50` | `E4 03` wrapper (`ADD ECX,0x8; JMP FUN_0040f010`) |
| `FUN_0040f010` | `0x40f010` | `E4 03` dispatcher (vtable `+0x38`) |
| `FUN_0040eff0` | `0x40eff0` | `E4 00` dispatcher (vtable `+0x2C`) |
| `FUN_00406450` | `0x406450` | top orchestrator, mode 0 (copy + lock + eject) |
| `FUN_00406770` | `0x406770` | top orchestrator, mode 1 (progress dialog + thread) |
| `FUN_00403db0` | `0x403db0` | lock/unlock flush (0 = OK, 1 = failed) |
| `FUN_0040c9b0` | `0x40c9b0` | eject (`CM_Request_Device_EjectA`; 1 = success) |
| `FUN_00407180` | `0x407180` | wizard "Next" handler (mode dispatch) |
| `FUN_004072a0` | `0x4072a0` | device detection (mode dispatch) |
| `FUN_00403a90` | `0x403a90` | update-job accessor (mode at `job+4`) |
| `FUN_004135e0` | `0x4135e0` | copy worker (extract + `FUN_00411130`) |
| `FUN_00413770` | `0x413770` | copy thread proc (calls `FUN_004135e0`, `EndDialog`) |
| `FUN_004137a0` | `0x4137a0` | `CUpdateProgress::OnInitDialog` (spawns copy thread) |
| `FUN_00401270` / `FUN_00401320` | `0x401270` / `0x401320` | command-line switch parsers |

## 5 — Ghidra method notes (recorded for reuse)

- `analyzeHeadless -postScript` does **not** discover `.py` scripts — not via custom
  `-scriptPath`, not via `~/ghidra_scripts`, not even when copied into the install's
  `Ghidra/Features/Base/ghidra_scripts/` (a pre-existing `.py`/`.java` pair resolved to
  the `.java`). `support/pyghidraRun` hangs waiting on stdin at the "Do you wish to
  install PyGhidra (y/n)?" prompt (killed after ~7 min at 0% CPU, no java process).
- **Working route: Java GhidraScript** (extends `GhidraScript`) copied into
  `~/tools/ghidra_12.2_PUBLIC/Ghidra/Features/Base/ghidra_scripts/` and run with
  `-postScript "<Name>"`. Gotchas: `ConsoleTaskMonitor()` needs `new`;
  `getReferencesTo()` in `GhidraScript` returns `Reference[]`, not `ReferenceIterator`.
- The decompiler loses arguments to indirect vtable tail-calls (it reports them as
  no-arg calls with a "Could not recover jumptable / Treating indirect jump as call"
  warning). The arguments were recovered from the **disassembly** (pushes before the
  call, `RET 0xN` stack cleanup on the null path) — e.g. the `E4 03` argument (0) is
  pushed by `FUN_00411130` at `0x4116a7` and passes through `FUN_00410e50` /
  `FUN_0040f010` (`RET 0x4`) to `FUN_0040fff0`'s `param_2` → `Cdb[11]`.
- The `E4 00`/`E4 03` CDB byte layouts were decoded from the `SCSI_PASS_THROUGH`
  struct fields in the decompilations and cross-checked against the struct layout
  (Length `0x2C` at offset 0, `CdbLength` 12 at offset 6, `SenseInfoLength` 24 at offset 7,
  `DataIn` at offset 8, `DataTransferLength` at 12, `TimeOutValue` at 16,
  `DataBufferOffset` at 20, `SenseInfoOffset` at 24, `Cdb[16]` at 28).

## 6 — Open questions

1. **What sets the mode flag (`job+4`)?** The accessor is `FUN_00403a90` (jobs array at
   wizard-page `+0x18c`, count at `+0x190`); the job's `+8` is the expected PID. The
   setter was not pinned. Decisive experiment: run the replacement against the real
   recorder in mass-storage mode and send `E4 03` — if the recorder reboots into update
   mode, the SCSI path is the firmware trigger regardless of the mode flag.
2. **Which PID is mass-storage mode?** Firmware shows `0x07B4:0x0240` and `0x07B4:0x0241`.
   The one that appears as a block device when the recorder is connected normally is
   the mode-0 target; the other is presumably the update/composite mode.
3. **Device-side meaning of `E4 00` / `E4 03`.** Map them to the firmware's
   `TrgtCtrlBeginUpdateRequest` / `TrgtCtrlEnableUpdate` / `TrgtCtrlEndUpdateRequest`
   by analysing the firmware image's SCSI command handler (next probe: Ghidra on
   `st1_firmware.bin`, ARM, find the CDB dispatch on opcode `0xE4`).
4. **Nature of the 48-byte entries interleaved in st2's resources** (e.g. 266 starts
   `34 12 01 00 8e 97 52 42…`).
5. **Exact destination base directory per flow** (the copy loops build
   `drive + base + manifest-relative-path`; `\System\Update\` is confirmed for the
   firmware file by the device-side string, but the base assembly was not pinned to a
   single line for the st2 content files).
6. **Exact trigger condition for the "driver … is not correctly installed" string.**
   The dependency (driver-key match in `FUN_0040c510`) is traced; the single call site
   that shows the string was not pinned.
7. **Meaning of the 4-byte `0x77` firmware header word** — believed to be the
   reset-vector `BL` offset (first word `77 00 00 eb` = ARM `BL`); confirm against the
   vector table.
8. **Which of st1/st2 the outer EXE runs first, and the exact `CreateProcessW`
   command lines.** The wizard class `CWWizard2SecondUpdate` implies st2 is second;
   the `-nc1`/`-nc2` flags are the stage selectors (stage number in app `+0x164`).
   Confirming the order needs the outer EXE's `CreateProcessW` call sites (not
   analysed — the outer EXE was only inventoried).

## 7 — Notes on method

- Trace-first: no trigger candidate was asserted until it was traced in the
  decompilation (and, for the `E4 03` argument, in the disassembly). The eject-only
  hypothesis from the string evidence was **not** taken as the answer — the SCSI path
  was found by following the vtable dispatchers, and both paths are reported.
- Return polarities were settled from disassembly, not just the decompilation:
  `FUN_00403db0` (lock) 0 = OK / 1 = failed (`0x40669e` region); `FUN_0040c9b0`
  (eject) 1 = success / 0 = failed (`0x4066d4` region).
- The `*(this+8) < 6` field was pinned to `dwMajorVersion` by the base constructor
  `FUN_0040b9c0`, which embeds an `OSVERSIONINFOA` at `this+4` and calls
  `GetVersionExA` into it.
- Web research used: Microsoft docs for `GUID_DEVINTERFACE_USB_HUB` and the
  `IOCTL_USB_*` values (pinvoke.net / Cahute), OM SYSTEM's manual firmware update
  procedure (2026-11-26).
