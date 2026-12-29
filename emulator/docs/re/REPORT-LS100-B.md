# REPORT-LS100-B — DM5 dual-boot second-slot design portability to LS-100

Date: 2026-12-29. Question: does Robbie's hardware-verified DM5 dual-boot
(repo `RDMurray/dm5-updater` HEAD 508fecf, cloned `~/workspace/dm5-updater`)
port to the Olympus LS-100 (LS100-A results)?

**Verdict: yes — it is a constants-and-key-table port, not a redesign.**
Every load-bearing piece has a verified LS-100 equivalent, mostly shifted
by exactly 4 bytes. Gate items before flashing: trigger-button pin pair
confirmation on hardware, USB PID / LUN selection, and SBPRC behaviour
over a full slot-2 load. Verified vs inferred separated throughout.

## 1. Miniboot: fits, with more room than DM5 (verified)

| Item | DM5 | LS-100 |
|---|---|---|
| Stub size / SRAM base | 4 KiB @ 0xa0000000 | 4 KiB @ 0xa0000000 |
| Zero tail | 0xDAC–0xFFF, 596 B | **0xDA8–0xFFF, 600 B** (last nonzero byte 0xDA7, measured) |
| DM5 Stage-1 size | 456 B (assembled, both default-slot modes) | fits, **144 B spare** |
| Loader fn | 0xa0000d08 | 0xa0000d04 |
| Hook instruction | 0xd64 `cmp r12,#0` (e35c0000) | **0xd60 `cmp r12,#0` (e35c0000, verified bytes)** |
| Hook resume / exit tail | 0xd68 / 0xd88 | 0xd64 / 0xd84 |
| eMMC read fn | 0xa0000c1c(lba,dst,size-1) | 0xa0000c18, same signature ((size>>9)+1 sectors, CMD18 0x12, ctrl 0x50090000) |
| Main size literal | 0xdf040c | 0xfac40c @0xda0 |
| Entry jump | 0x30000000 | **0x300000cc** (literal @0xda4) — header entry field must carry this |
| Stacks | SP 0xa001fff0 | IRQ 0xa001fefc / SVC 0xa001fff0 |
| Second vector table | main image 0x1000 (live) | main image 0x1000 (live, vectors →0x300000e0 etc.); miniboot vectors 0x0–0x27 `bl` stubs |

Loader start sector: ROM-left controller regs +8/+0xc, +0x200 if flag
clear else +1 (decompiled 0xa0000d04). Reconciled with §2: stock image
programmed at LBA 1, miniboot LBA 1–8, **main begins LBA 9**, same as
DM5. The +0x200 branch is the byte-addressed (non-HC) variant the DM5
stub already handles via saved r12 (`lsl #9` when r12==0); LS-100 hook
at 0xd60 is the same `cmp r12,#0` decision point. No verification in
loader (LS100-A). Scratch header buffer 0x33f00000 is inside 64 MB SDRAM.

## 2. eMMC partitions: room for slot 2 at the DM5 offset (verified)

Factory MBR template embedded at file 0xF736B0 / VA 0x30F726B0 (only
plausible MBR sector in image; next sector is FAT16 BPB template):

| Entry | Type | Start LBA | Sectors | Size | Role |
|---|---|---|---|---|---|
| p0 | 0x06 | 1 | 130,945 | 67,043,840 B (63.94 MiB) | raw firmware partition |
| — | — | 130,946 | 349 | gap | |
| p1 | 0x06 | 131,295 | 1,048,353 | 511.89 MiB | **B: system** (BPB hidden-sectors=131,295, FAT16) |
| — | — | 1,179,648 | 8,192 | 4 MiB gap | |
| p2 | 0x0B | 1,187,840 | 7,200,768 | 3,516 MiB | user (RECORDER), resized to disk end at divide |
| p3 | 0x00 | 0 | 0 | — | empty |

USB MSC presents p2 as whole disk (LBA translation in FUN_300A417C).

- Stock image 16,438,284 B = 32,107 sectors, LBA 1–32,107.
  **Correction to an interim claim: it does NOT cross 16 MiB** —
  end offset 0xfad40c, 338,932 B spare before 0x1000000.
- Free in p0 after stock: **98,838 sectors = 50,605,056 B** (~48 MiB).
- **Proposed slot 2 = DM5 layout unchanged:** header LBA 32,769
  (16 MiB offset), payload LBA 32,770. Clone payload = main image
  16,434,188 B; dual-boot file total 33,211,916 B, margin to p0 cap
  33,831,924 B; payload end LBA 64,869 excl., 66,426 sectors before B:.
  Max slot-2 payload at this offset ≈ 50 MB. (32 MiB offset also fits;
  unnecessary.)
- Step 2 programming (FUN_3006DDDC): 1 MiB chunks, raw write cmd,
  starting LBA 1, exactly file size rounded to sectors, no
  checksum/signature/version/DeviceID check, no read-back.

## 3. Button read: EMMA-direct, superset of DM5 matrix (verified pins, inferred names)

Scan fn 0x3004e3b0 + table 0x301b4f94: **rows GIO 86,108,109,85,111;
cols GIO 7,3,2,8; 5×4=20 positions**, active-low, bit=row*4+col,
mask 0xfffff. DM5 matrix (rows 86,108,109,85 × cols 7,3,2) is exactly
the first 4×3 submatrix. Bits 17–19 (row 111, cols 3/2/8) have no key
code in dispatch FUN_30090baa — likely unpopulated.

- **SBPRC not involved in matrix scan.** SBPRC bus is SPI0 0xc0120000
  (same as DM5); `SBProc KEY_INT!!` handler only logs (wake/notify);
  power button nONKEY is SBPRC-only (cannot be trigger); HOLD = GIO4
  discrete + SBPRC _HOLD_EN (do not use).
- Miniboot CHG init already leaves cols 7/3/2 as GPIO with pull-up
  (PINSEL_G000=0x55000000, PULL0=0x55555555); col 8 GPIO but no
  pull-up (stub must set nibble 5 if used); rows 85/86 muxed alt-fn,
  must mux to GPIO + restore — DM5 stub already does exactly this.
- **Button names not in firmware.** By DM5 wiring analogy only
  (inference): F1-analog = row 85/col 7 (bit 12, code 0x11). Needs
  hardware press confirmation (checker `key_state` or Stage-1 probe)
  before naming the trigger. Discrete pins GIO 4(HOLD),6,35,45,46,77,78
  identities unknown.

## 4. Update engine: slot 2 survives stock updates (verified write enumeration)

Full update FUN_3006EA38: save serial → close FS → divide/mkfs
(FUN_300AAD14) → mount → program t4018_firm.bin at LBA 1 → copy
resources D:→B: (omf/alarm/OL_GUIDE/OL_MANUAL) → restore serial.
Divide writes only: MBR LBA0 (p0/p1 preserved verbatim, p2 resized),
BPB at p1.start and p2.start, FAT/root zeroing at p1/p2 only.
**No Step-1 write touches LBA 1…p1.start−1**, and Step 2 writes only
file size at LBA 1 — so slot 2 at LBA 32,769 **survives a stock full
update** (high confidence). What divide does wipe: B: FAT/root
(resources recopied) and user partition filesystem (recordings lost).

Trigger selection: mailbox msg 8 = full divide, msg 4/16 =
program-only; USB path FUN_301240B4: flag 0x8051 clear → divide,
set → program-only. Flag semantics/setter unknown. No firmware-file
verification before divide — file first opened in Step 2, after
formatting. (Same hazard shape as DM5; dual-boot flashing should use
program-only path and verified image.)

Updater side: no size/ARM-header/checksum check in LS-100 Windows
updater. Correction to task shorthand: **DM5 also uses E0 0B** model
ID (expects 21; E0 BE is version query); LS-100 expects **29**.
DM5 custom-image checks (size ≤137,086×512, byte[3]==0xEB,
[0x1000]==18f09fe5) — LS-100 stock passes header checks; adapt cap to
**67,043,840 B**, filename t4018_firm.bin, model ID 29, PID unknown,
two-LUN selection, resource staging if divide path expected.

## 5. Code sharing estimate

Repo LOC: QEMU machine 3,153; tools 1,632 (builder 637); UI/control
1,882; tests 1,361; linux-updater 678; firmware_mod 5,816.

- **Dual-boot builder ~90%:** assembler/header/checksum/2-phase scan/
  fallback unchanged. Constants: hook 0xd60, resume 0xd64, exit 0xd84,
  read 0xc18, tail 0xda8/600 B, entry 0x300000cc, stock size, key
  table +row111/col8, drop DM5 banner/version patches (LS-100 version
  string offsets TBD if clone-tagging wanted).
- **Linux updater ~85–90%:** CDBs already identical (E0 0B, E0 02/00/01,
  E4 00/E4 03). Changes: ID 29, filename, PID, size cap, LUN handling.
- **QEMU machine ~70–80% SoC core:** same EM1-D512 (AINT/UART/SDHI/
  DMAC/PCM0/DSP OMF HLE/GIO/CHG/SPI-sbprc/I2C). Deltas: 5×4 keys +
  discrete pins, LCD unknown res RGB666 (DM5 240×320 RGB565),
  ADAU1761 I2C codec, larger SBPRC map (57 GIO, backlight, charge,
  KEY_INT/HOLD/nONKEY, reg-1 boot bits), 4 GB eMMC layout above,
  DSP shared-mem/OMF set, phantom/mic GIOs, USB descriptors/PID.
- **Overlay SDK: concept 100%, code ~20–30%.** dm5_sdk.h addresses all
  DM5-specific; 2 MiB carve-out 0x33600000 needs LS-100 heap-map check
  (globals 0x30f6xxxx–0x30fbxxxx, refs to ~0x31880000).
- Trees: t4018_camera (222 paths, 31 modules, banner 110908-01) vs
  DM5 T2020 (110920-01) — same platform generation, 12 days apart.
  No binary-overlap percentage computed (no DM5 binary in scope).

## 6. LS-100-specific risks / blockers

1. **Trigger button identity unconfirmed** (F1=85/7 inferred). Wrong
   pin = slot 2 unreachable, but fallback keeps stock boot safe.
2. **USB PID / LUN selection unknown** — flashing path needs lsusb +
   volume identification on Robbie's unit (two LUNs: internal vs SD).
3. **SBPRC watchdog/power timeout unproven:** no WDT kick found in
   walked code; stock miniboot already loads 16.4 MB with no SBPRC
   contact, slot-2 load+checksum similar duration — risk low, not zero.
   Custom OS that never inits SPI0/SBPRC is the exposure; stock-clone
   slot 2 avoids it.
4. **BOOT_SEL/SD-boot recovery unverified** on LS-100 board; corrupted
   p0 recovery path unknown (same caveat class as DM5 pre-dual-boot;
   fail-safe fallback + checksum is the mitigation).
5. C:/D: drive-letter mapping unresolved (program paths read
   D:/system/update/... yet updater stages to USB-exposed p2) — affects
   resource staging, not slot-2 boot.
6. Flag 0x8051 divide-vs-program-only semantics unknown — a divide-path
   flash wipes user recordings (not slot 2). Confirm which path a
   normal E4 03 update takes before first flash; back up recordings.
7. Larger image is not a blocker: fits p0 with ~32 MiB margin;
   entry +0xcc and col-8 pull-up are the only new stub details.

## 7. Port plan (ordered)

Static/emulation first:
1. Fork builder constants (hook/read/tail/entry/key table/slot offset
   unchanged 16 MiB); build clone-slot2 image (stock main, entry
   0x300000cc in header); unit-test header/checksum/fallback logic.
2. Adapt linux-updater (ID 29, filename, 67,043,840 cap, header checks).
3. QEMU: clone DM5 machine, LS-100 key matrix + partition layout +
   SBPRC regfile stubs; boot stock, then dual-boot both slots,
   checksum-failure fallback. (LCD/codec fidelity not needed for boot.)
4. Find LS-100 version-string offsets if clone tagging wanted.

Hardware (Robbie's unit, smallest first):
5. `lsusb` in MSC/audio/HID modes; identify LUNs/volumes. Read-only.
6. Checker `key_state` press test to name F1 pin pair (if shell
   reachable), else Stage-1 probe image flashed program-only with
   fallback — first flash milestone: **normal boot still stock,
   held-button boot reaches clone slot 2** (distinguishable version
   tag), any error falls back.
7. Confirm update path taken (divide vs program-only) + recording
   backup before any flash; verify slot 2 survives a subsequent
   stock program-only update.
8. Only then overlay/custom slot-2 work; SBPRC init requirements
   checked before any non-stock OS.

**Smallest first milestone:** steps 1–3 in emulation (dual-boot image
boots both slots in QEMU with fallback), then step 5–6 hardware
confirmation. No flashing needed to reach it.

## Holes

Trigger naming, USB PID, C:/D: mapping, flag 0x8051, SBPRC timeout,
BOOT_SEL strapping, actual eMMC sector count, LCD/codec details for
QEMU fidelity, DM5/LS-100 binary overlap %. Work dir:
`~/workspace/ls100-analysis/run-LS100-B/` (this report is the output;
analysis was read-only over run-LS100-A + dm5-updater).
