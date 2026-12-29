# REPORT-LS100-A — Olympus LS-100 firmware first analysis pass

Date: 2026-12-29. Run LS100-A. Input: `~/workspace/ls100-analysis/LS100_FWUPDATE_V140.exe`
(17,559,552 bytes, SHA-256 `4f16993cdf6308341e77c362a35b643ca4a479ab36c3ad5018cb2b2ef1c266a3`),
Robbie's Drive backup of the final Ver.1.40 updater (released 2015-11-26).
Work directory: `~/workspace/ls100-analysis/run-LS100-A/`.
Method: PE resource-tree parse, entropy/pointer/literal-pool scans, Capstone
disassembly of boot code, strings analysis, Ghidra 12.2 headless full
decompilation (ARM:LE:32:v6), web research for part identification.
Verified facts and inferences are labelled. Nothing here was transferred
from the DM5/RC-505/PacMate/Apex projects; where LS-100 evidence happens to
resemble another project, that is noted as an observation from this binary.

## 1. Carve result

The updater is a PE32 GUI x86 program, 4 sections (`.text` 0x1000/0x4e000,
`.rdata` 0x4f000/0x13000, `.data` 0x62000/0x4000, `.rsrc` raw 0x66000 size
0x1059000). No overlay: file ends exactly at end of `.rsrc`. All payload is
in resources. A custom resource type `BIN` (language 1024) holds:

| ID | exe offset | size | SHA-256 (first 16) | identity |
|----|-----------|------|--------------------|----------|
| 159 | 0x66e28 | 30,159 | d49dd4196b63ada7 | JPEG 400x232 wizard image |
| 160 | 0x6e3f8 | 22,641 | 80227b7ba11ea6e2 | JPEG 400x232 wizard image |
| 161 | 0x73c6c | 28,885 | 8c6086c9022e8cef | JPEG 400x232 wizard image |
| 165 | 0x7ad44 | 139,264 | f800feacca931be9 | PE32 DLL `DSSCancel.dll` |
| 204 | 0x9cd44 | 240 | b49beae0cfa732e1 | INI (see below) |
| 206 | 0x9ce34 | 69,100 | b11180491bfb8d4e | UTF-16LE multilingual string table |
| 207 | 0xadc20 | 389,120 | a88e077eef111023 | PE32 DLL `OlyGloss.dll` |
| 250 | 0x10cc20 | 60 | e3f89119a2cbdf93 | UTF-16LE `251 16438284 t4018_firm.bin` |
| 251 | 0x10cc5c | 16,438,284 | 8be8db7e95d83dd6 | **firmware `t4018_firm.bin`** |

Full SHA-256 of firmware: `8be8db7e95d83dd65db5b75323a2a1165bfe4de945bfc69aa646fecd1700baa3`.
Extracted to `run-LS100-A/resource_BIN_<id>.bin`; firmware also
`run-LS100-A/t4018_firm.bin`, split into `miniboot.bin` (first 0x1000 bytes)
and `main.bin` (remaining 16,434,188 bytes, 0xfac40c).

INI resource 204: `[FIRMWARE] DeviceID=29, Type=CUSTOMER, Target=FIRM,
TargetModel=, Version=1.40`; `[RESOURCE]` sizes matching the BIN entries
above. Resource 250 is the firmware manifest line (resource ID, size, name).

**Compression/encryption: none at the top level (verified).** The firmware
starts with ARM little-endian vector/entry code, contains plaintext source
paths and UI strings throughout, and entropy per 256 KB block is 6.1–7.0 in
the code region, 0.94–4.24 in data/resource regions (high zero/0xff
fractions), ~5.1–6.1 in the embedded audio/resource region, up to 7.75 in
the tail data region — no block looks like ciphertext or a compressed
stream, and no ZIP/gzip/bzip2/xz/ELF magic exists. Individual embedded
assets (DSS audio, DSP modules, guidance) may of course be encoded formats.

## 2. Firmware structure, architecture, load base

Verified from the binary:

- **Two-stage image.** First 4 KB = "miniboot" (ARM code, vectors at 0x0 are
  `bl` stubs to handlers at 0x1e4, 0x5f0, 0x2b8, 0x700, 0x3a4, 0xad0, 0x38c,
  0x8f8, 0x2f8, 0x78). Entry code sets IRQ/SVC stacks near 0xa001fefc /
  0xa001fff0 (128 KB SRAM at 0xa0000000), plants a word at 0xa001fff0, and
  calls the loader at 0xd04.
- **Loader (0xd04):** uses storage controller base **0x50090000**; reads a
  32-bit value from controller regs +8/+0xc (left by the SoC ROM), derives
  a start sector (+0x200 or +1 depending on a flag bit), issues command
  0x12 (CMD18-style multi-block read) via helper 0xbb8/0xc18 reading
  halfwords from data port +0x60, loads **0xfac40c bytes** (file size minus
  4 KB) to **0x30000000**, then `blx 0x300000cc`. No checksum, signature,
  version or magic check was seen in the walked loader path (classification:
  instruction-level walk of 0x0–0xe00; the rest of miniboot is PLL/memory/
  CP15 init). [Inference: same no-verification pattern as other Olympus
  EMMA recorders, but stated here only for the walked LS-100 code.]
- **Main image** = file+0x1000 loaded at **0x30000000** (SDRAM). Vector table
  at file 0x1000: `ldr pc,[pc,#0x18]` entries pointing to 0x300000e0,
  0x301b145c, 0x301b14bc, 0x301b14f0, 0x301b1500, 0x301b1534, 0x301b1510.
  IRQ handler at file 0x1044 reads interrupt status regs 0xc0020018 /
  0xc002001c / 0xc002010c.
- **ISA:** ARMv6, little-endian. Startup/miniboot in ARM mode; application
  code mostly **Thumb** (dense `push {…,lr}` / literal-pool pattern;
  `uxth` present, requiring ARMv6+). CP15 usage is ARMv5/v6-style
  (cache/TLB invalidate, domain access = 5, TTBR, SCTLR literal 0x00c03805,
  high vectors) — consistent with ARM1176-class core, not Cortex-M.
- **Load-base proof:** Thumb+ARM literal-pool scan of file 0x1000–0x1d0000
  (28,291 Thumb literals): dominant clusters 0x30f60000 (3,715),
  0x30f70000, 0x30fa0000, 0x301b0000, 0x301d0000; literals minus 0x30000000
  land in-file 1,602 times in the ARM-only scan (926 at printable-string
  starts) vs 17 for 0xa0000000. Data/BSS globals sit at 0x30f60000–
  0x30fbxxxx, heap/buffers referenced up to ~0x31880000, so RAM extends at
  least to ~0x31900000 (≥25 MB used).
- **RTOS: T-Kernel / μITRON (verified strings):** "Not executing
  T-Kernel/OS SVC", "T-Kernel/OS SVC in execution", `KERNEL_FIRST_MEMALLOC_BLOCK`,
  "[HELP] uITRON:", `TKernelStkSz`, `TKernelHeapSz`, "SWI #6 (T-Kernel/OS &
  Extended SVC)", "SWI #9 (T-Kernel/DS)", `add_tkernel`/`del_tkernel`,
  plus `tk_cre_mpf`/`tk_get_mpl` error strings. A checker/shell with
  `[HELP]` command groups (uITRON, i2c, spi, Key, sbprc, LEDC, SCRN, USB,
  UPDATE, CHECKER TFT, codec, rtc, Tuner, Metronome, Guidance, …) is built
  into the production firmware.
- **Build identity:** source tree `C:\work\t4018_camera\build\olympus\source\…`
  (t4018 = internal project codename; `_camera` indicates Olympus camera-
  platform codebase reuse — inference, no public documentation found).
  Banner "Olympus Imaging build 110908-01". DSS codec strings dated
  "Oct 21 2015" (QP_ENC_V6/QP_DEC_V6). Modules include application/menu,
  application/preference (82 files), aud_ctrl, playmulti, voice, playback,
  usb_mng, update, sys_boot, sub_proc, checker, charge, key_mtrx, led,
  mic_mng, gain_mng, ptm_mng (phantom), effector, edit, dss_sdk, shell,
  agent, schedule, dtbase, time_mng, soundbeep, rmt_mng, vol_mng, codec.
- **Image layout (file offsets):** 0x0–0xfff miniboot; 0x1000–~0x1c0000
  main code+rodata interleaved (big rodata blobs ~0x40000–0x80000 codec DSP
  program/params, ~0x100000–0x140000); ~0x1c0000–0x680000 low-entropy data
  (fonts/images/padding, 0x200000 block 62% 0xff erased-flash-like,
  0x540000–0x640000 ~90% zero); 0x680000–0xd40000 embedded resource/audio
  data (ent ~5.1–6.1, not code); 0xd40000–0xe80000 sparse data (75% zero);
  0xe80000–end .data/.rodata tail (assert-path string table, T-Kernel
  config strings at 0xf6bxxx, globals referenced as 0x30f6xxxx). The whole
  main image is loaded to SDRAM as one blob; resource files (alarm WAVs,
  guidance, OMF DSP modules, images) are extracted to the eMMC filesystem
  by the update engine (see §5).

## 3. Ghidra decompilation

Ghidra 12.2 headless, `ARM:LE:32:v6`, BinaryLoader, project
`run-LS100-A/ghidra_proj/LS100A` (programs: main.bin, miniboot.bin,
updater.exe copy).

- **Main image** (base 0x30000000): **8,073 functions found, 7,979
  decompiled OK, 94 failures** (all "Bad instruction count exceeded" —
  functions where auto-analysis merged data/rodata into the body; listed
  in `decompiled_main/_summary.txt`). Output: `run-LS100-A/decompiled_main/`
  (7,980 files incl. summary), one `0x<addr>.c` per function.
- **Miniboot** (base 0xa0000000): auto-analysis found only 3 functions;
  after seeding entry points from the vector table (script
  `ghidra_scripts/MakeFuncs.java`), **17/17 decompiled OK** in
  `run-LS100-A/decompiled_miniboot/`. Loader decompilation confirms §2:
  controller 0x50090000, start sector +0x200/+1, size literal 0xfac40c,
  destination 0x30000000, call through literal 0x300000cc, no verification.
- **Windows updater** (x86 PE, for mechanism): **3,161/3,161 decompiled
  OK** in `run-LS100-A/decompiled_updater/`.

## 4. Hardware identification

Confidence: **verified** = string/register evidence in this binary;
**high** = binary evidence + datasheet match; **inference** = labelled.

- **SoC: NEC/Renesas EMMA Mobile-1 D512 (EM1-D512) — verified.** String
  "NEC Electronics Corporation / EMMA Mobile-1 D512" at file 0x6cee0;
  peripheral bases 0xc0110000 (clock/PLL/system control), 0xc00f0000,
  0xc00a1000, 0xc00a2000, 0xc0140000, 0xc0020000 (interrupt), 0xc0050000,
  0x50090000 (eMMC/SD host) match the EM1-D512 map. Datasheet (web):
  ARM1176JZF-S max 500 MHz, 32 KB I/D caches; SPXK701 DSP max 500 MHz;
  **512 Mbit (64 MB) Mobile DDR SDRAM in-package** (SiP MC-10118B);
  128 KB SRAM at 0xa0000000. That explains ≥25 MB RAM usage at 0x30000000
  with no external RAM chip. Sources: Renesas datasheet R19DS0008EJ0700
  via partstack; linuxdevices EMMA Mobile 1 summary.
- **Audio codec: Analog Devices ADAU1761 — verified driver, high
  confidence part.** `codec\adau1761.c`; debug strings "CODEC: Addr
  0x%2x%2x: Data 0x%2x" (16-bit register subaddress, matching ADAU1761
  control port), set_dsp_prog/param/ram/initial (SigmaDSP program loading),
  set_clk44/48/88/96, "CODEC Sampling 96.0/88.2/48.0/44.1kHz", ALC
  synchro/asynchro, limiter (dlimit), lowcut 100/300 Hz, notch, EQ,
  gains 0–35 dB, set_hp_ply/set_sp_ply, set_adc_mute, mic power,
  set_tuner_L/R, "CODEC AUDIO CLASS". Datasheet: SigmaDSP 50 MIPS,
  24-bit ADC/DAC, 8–96 kHz, I2C/SPI control, I2C addr 0x38–0x3b strapped
  by ADDR1/ADDR0 (strap used here unknown — needs decompilation of the
  I2C write call or hardware). The 96 kHz ceiling matches LS-100 spec.
- **DSP:** two layers — EMMA SPXK701 running OMF modules
  (`B:/system/omf/omf_dsp.em1`, `omf_me_mp3d.em1`, `omf_me_wmad.em1`,
  `omf_me_reverb.em1`, `omf_me_eq.em1`, `omf_me_src.em1`, `omf_me_ns.em1`,
  `omf_me_euphony.em1`, `omf_me_jpegd.em1`, `omf_me_dvm.em1`,
  `omf_config.bin`) for MP3/WMA decode, reverb, EQ, SRC, noise suppression;
  plus ADAU1761 SigmaDSP for codec-side processing (limiter/ALC/EQ).
  Pitch shift (`aud_ctrl\filter\aud_pitch_shift_if.c`), DSS encode/decode
  (QP_ENC_V6/QP_DEC_V6, DSS crypto is for DSS audio files only).
- **Storage: eMMC internal + microSD — verified.** "****** eMMC Boot
  Start ******", `FsSetupDisk :EMMC`, `FsSetupDisk :mSD`,
  `f_set_card_notify :EMMC/:mSD`, mmcDriverInit/Exit, FAT12/16/32 strings.
  Published spec: 4 GB internal flash, SD/SDHC/SDXC slot. Drive letters:
  B: (system/resource partition: `B:/system/alarm/*.wav`,
  `B:/system/img/l1a_80x48rgb666.bin`, `B:/system/checker/Pc200001.bin`,
  `B:/SYSTEM/OL_GUIDE/EN/`), C:/D: (recorder/update:
  `D:/system/update/t4018_firm.bin`, `c:/system/update`,
  `system/T4018_schedule_info.dat`, `RECORDER/FOLDER_A…G`).
- **LCD:** colour TFT, RGB666 layer format (also RGB565, YUV422/420 layer
  formats in display driver), layers L0/L1A/L1B/L1C/L2AP/L2AQ/L2BP/L2BQ/BG,
  PWM backlight via sub-processor (`sbprc, bkl`), `_LCD_RST` GPIO.
  Published: 2.0" full-colour LCD 42×34.5 mm, LED backlight; pixel
  resolution not published and not yet pinned from firmware (80×48 and
  112×84 are embedded image asset sizes, not panel size). Panel controller
  part unknown.
- **USB:** device + host. Mass storage, USB audio class
  (`UsbAudio_Create`, `UsbFunc_Audio_Init`), HID (`UsbFunc_Hid_Init`),
  string function; host mode for CD writing/remote (`GblEvtSetUSBHRemote`,
  PrefCDWrite). **VID 0x07b4 verified** in updater device matching
  (`FUN_004070e0`: VID compared to 0x7b4, PID compared to a config-table
  value, so PID is data-driven, not a code constant). PID not yet pinned
  statically — needs the config table decoded or `lsusb` on Robbie's unit.
  `_USB_RST`, `_ID_PHY` GPIOs; USB charge AC/VBUS modes, CHG_BUCK
  400/700 mA.
- **Sub-processor (SBPRC):** separate always-on controller handling power,
  charge info, key interrupt ("SBProc KEY_INT!!"), backlight PWM, GPIO
  expander pins 1–57 (verified list): LD_48V, EN48V, TL233/236/237/226,
  JUDGE1/2, INPUT_SEL0–7, GAIN_CNT1/2/3L/3R, EQ_ON, _LCD_RST, _USB_RST,
  PEAK_LED_LCH/RCH, REC_LED, LED_BLU, LED_ORG, MIC_AMPS_PWR, SPK_VOL_SEL,
  VOL_ADC_EN, REMOTE_SEL, LINE_CNT, V24_ON_L/R, _ID_PHY, VBAT_LOCK, TH_EN,
  _HOLD_EN, TBAT_EN, PS5V, EXP_MIC_PWR_5_0, EXP_MIC_PWR_3_0,
  EXP_MIC_AMP_PWR, EXP_PTM_AMP_PWR, EXP_V48_ON_R/L, EXP_SPK_EN, EXP_HP_EN.
  Checker: `sbprc red/wrt/gio/pwr/bkl/info/sleep/suspend`. Part identity
  unknown (custom Olympus sub-CPU/PMIC-class device — inference).
- **RTC: Ricoh R2023 — high confidence.** `sub_proc\drv\r2023.c`, rtc
  checker commands, RTC alarm, "32 RTC INTB". R2023 is a Ricoh (now
  Nisshinbo) I2C RTC, addr 0x32, 32.768 kHz output, periodic interrupt.
- **Phantom/mic power:** ptm_mng module, `ptmpwr_24v`, `ptmpwr_48v`,
  PrefPhantomPower, PrefPluginPower, PrefMicPower; GPIOs EN48V/LD_48V,
  V24_ON_L/R, EXP_V48_ON_L/R — 48 V/24 V phantom per channel, plug-in
  power for 3.5 mm mic. Published: dual XLR/phone combo, phantom
  48/24 V <20 mA total.
- **Keys/LEDs:** key matrix driver (`key_mtrx`, checker Key Matrix
  valid_port/key_state/Circuit), function-key assignment prefs; LED
  controller modes PEAK_L/R, USB, CHARGE, HOLD, REC (on/blink/cycle).
- **Tuner/metronome:** software (ChromaticTuner.c, Metronome.c,
  RecorderMetronome.c, codec set_tuner_L/R routing); no dedicated tuner
  hardware. Slate tone (V1.40 feature) likewise software.
- **Battery/charge:** charge module, battery ADC/temp checks, CHG_BUCK
  USB 400/700 mA, USB charge AC/VBUS; published LI-50B 3.7 V 925 mAh.
  Charger/PMIC part not named in strings.
- **Board architecture (web, manufacturer-derived via B&H):** separate
  audio and system boards with independent power; audio board has capless
  Class-G earphone amp, Class-D speaker amp, instrumentation amp for XLR,
  mic amp, unnamed codec; system board "Multimedia Processor" + power
  manager. Consistent with EMMA + ADAU1761 + SBPRC findings, not verified
  for this unit. No teardown/FCC internal photos found (non-radio device,
  Part 15B declaration; no LS-100 FCC ID).

## 5. Update mechanism and boot flow

Updater-side (verified from decompiled updater, 3,161 functions, plus
delegated updater analysis with Ghidra confirmation of CDB layouts):
**both filesystem copy and SCSI vendor-command trigger. No eject in the
LS-100 path.**

- Identity: OriginalFilename `T4018_v1400.exe`, PrivateBuild 1.1.2,
  MFC wizard; CLI `-drive: -silent -dm -nc2 -nc1`; resources extracted to
  temp `OFW` folder (FwUpDate.ini, Glossaries.txt, OlyGloss.dll =
  localisation only, DssCancel.dll = AutoPlay suppression).
- Device detection is **SCSI DeviceID-based, not USB PID**: scan drives
  C:–Z:, removable only, open `\\.\X:`, INQUIRY (vendor must start
  "OLYMPUS"), then vendor CDB **`E0 0B 00 04`** (data-in 0x100) returns a
  byte-swapped dword compared to ini **DeviceID=29** (Olympus model ID).
  Two-LUN disambiguation via IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS
  [inference: internal memory vs SD]. The alternative PID path
  (CUpdateFirmwarePID, SetupDi, **VID 0x07b4** constant at 0x407267, PID
  from ini `PID` key) is not used by this build — ini has no PID key and
  **no LS-100 PID constant exists in the exe**.
- Version/busy queries: `E0 02 00 12` / `E0 00 00 08` return 8-char
  version/model strings compared to ini Version/TargetModel (field
  assignment partly inferred); `E0 01 08…` busy check (byte==3 → E2
  command via pass-through-direct, "Device is busy"). Other library CDBs
  (E0 12, E4 01/02/04/05/06) present but not called in this flow.
- Pre-checks: admin, DSS Player/Sonority not running, volume-lock test
  (FSCTL_LOCK_VOLUME retry 20×500 ms), free-space check (error 6).
- Copy: `CopyFileExA` to **`<drive>:\System\Update\t4018_firm.bin`**
  (matches firmware `D:/system/update/t4018_firm.bin`), 200 ms pause.
  **No PC-side checksum/hash/signature verification found** (no crypto
  imports/strings); integrity = file size + copy success + SCSI status +
  device-side work during E4 03.
- Trigger (Ghidra-confirmed): Sleep 2200 ms, "Verifying the firmware"
  phase, open `\\.\X:`, **E4 00** (12-byte CDB, args zero, data-in 0x100,
  timeout 2 s; then polls volume info expecting disappearance —
  prepare/unmount inference; failure = error 7), Sleep 5000 ms,
  **E4 03** (CDB `E4 03 00…`, no data, timeout **300 s** — device flashes
  during this call; failure = error 8), Sleep 5000 ms, success.
  `CM_Request_Device_EjectA` is called only in the PID-class flow, not
  for LS-100. Error map: 5 disconnected, 6 no disk space, 7 cannot
  start, 8 update failed (strings 13016/13017/13018).

Firmware-side update engine (verified strings, `update\com\update_op.c`,
`update_divide.c`, `update_obj.c`): looks for
`D:/system/update/t4018_firm.bin`; "****** eMMC Boot Start ******",
Step1 partition divide (close filesystem, partition divide, `f_mkfs()`,
drive mount), Step2 program update (file copy), then updates resource
files omf / alarm / ol_guide / ol_manual with OK/NG logging, "eMMC Boot
End". So the update repartitions/reformats eMMC areas and rewrites the
firmware image plus extracted resources — the point of no return is the
partition/mkfs step. No signature/checksum verification has been found in
the walked miniboot loader; whether the update engine verifies the file
before programming is an open decompilation question.

Boot flow (static): SoC ROM (BOOT_SEL strapping) loads miniboot 4 KB from
eMMC into SRAM 0xa0000000 → miniboot inits PLL/memory/CP15, reads main
image (0xfac40c bytes) from eMMC via 0x50090000 to SDRAM 0x30000000,
jumps 0x300000cc → main startup (vectors at 0x30000000, IRQ regs
0xc0020xxx) → T-Kernel + application. [Inference: BOOT_SEL SD-boot ROM
path exists on EM1-D512 per its manual Appendix C, as on other EMMA
devices; LS-100 strapping unknown, needs hardware.]

## 6. Memory map summary

| Region | Address | Evidence |
|--------|---------|----------|
| SRAM (miniboot, stacks) | 0xa0000000–0xa001ffff | stack literals 0xa001fefc/0xa001fff0 |
| SDRAM (64 MB in-package) | 0x30000000–0x33ffffff | load base, literals to ~0x31880000 |
| Main image in SDRAM | 0x30000000–0x30fac40b | loader size 0xfac40c |
| Globals/BSS | 0x30f60000–0x30fbxxxx | literal clusters |
| Interrupt controller | 0xc0020000 | IRQ handler regs +0x18/+0x1c/+0x10c |
| USB/other peripherals | 0xc0050000, 0xc00a1000/2000, 0xc00f0000, 0xc0140000 | literal pools (exact assignment TBD) |
| Clock/PLL/system control | 0xc0110000 | miniboot init |
| eMMC/SD host | 0x50090000 | miniboot loader, CMD18-style read |
| High vectors | 0xffff0000 (MMU) | SCTLR literal 0x00c03805 |

## 7. Open questions / next probes

1. USB PID(s) per mode (mass storage / audio / HID / composite) — decompile
   descriptor setup, or `lsusb` on Robbie's LS-100 in each USB class mode.
2. ADAU1761 I2C address strap and register-write sequence — decompile
   codec driver I2C calls.
3. LCD panel resolution/controller — decompile display init; asset sizes
   are not panel size.
4. SBPRC sub-processor part identity and bus protocol (register read/write
   checker exists: `sbprc, red/wrt`).
5. Update-engine verification (any checksum/version/DeviceID check before
   partition divide) and exact eMMC partition layout/sizes.
6. BOOT_SEL strapping / SD-boot recovery path on the real board (needs
   hardware inspection; do not assume from other EMMA devices).
7. Checker/shell access route on production unit (UART? USB HID?) —
   `DEBUGPORT`/`RsDrvEnable`/`ConsDrvEnable` config strings exist.
8. eMMC part/size and partition map; SD host assignment (which EMMA SD
   controller is eMMC vs card slot).
9. Charger/PMIC part; audio-board amps (Class-G/Class-D) part numbers —
   board photos would settle several of these at once.

## 8. Files

- `run-LS100-A/t4018_firm.bin` (SHA-256 8be8db7e…), `miniboot.bin`
  (4,096 B, SHA-256 `5723552d1ef1de51821edb2da77bcebe9ce07461dda6f021bc883658c5b2452f`),
  `main.bin` (16,434,188 B, SHA-256
  `bece422be82b361e03ebc3763d7d9be4132e77b0f50ded86a00e663f87ae262b`),
  `resource_BIN_*.bin`, `strings.txt` (151,458 lines)
- Ghidra project: `run-LS100-A/ghidra_proj/LS100A`
- Decompiled: `run-LS100-A/decompiled_main/` (7,979 OK / 94 fail),
  `decompiled_miniboot/` (17/17), `decompiled_updater/` (3,161/3,161);
  logs `ghidra_main.log`, `ghidra_miniboot*.log`, `ghidra_updater.log`;
  scripts `ghidra_scripts/DecompileRange.java`, `MakeFuncs.java`

Web sources: Renesas EM1-D512 datasheet/manual references
(partstack R19DS0008EJ0700; pdfroom R19UH0030EJ0800), linuxdevices EMMA
Mobile 1 summary, Analog Devices ADAU1761 datasheet Rev. F (Mouser),
ADI ADAU1361 Linux driver page (I2C straps), Nisshinbo R2023 series page,
B&H LS-100 listing (board architecture), Olympus-derived spec page
(display/battery), Crutchfield/New Atlas (USB connector — conflicting,
Mini-B better supported), SonicState launch note (card capacities).
No LS-100 teardown, internal photos, service manual or FCC filing found;
`t4018`/`t4018_camera` has no public documentation.
