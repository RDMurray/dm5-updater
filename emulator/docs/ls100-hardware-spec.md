# Olympus LS-100 — hardware / firmware specification

Consolidated from REPORT-LS100-A/B (in `docs/re/`). Verified vs inferred
labelled. Separate device from DM-5; shared EMMA platform facts were
verified independently in the LS-100 binary.

## Firmware

- Final release Ver.1.40 (2015-11-26). Updater `LS100_FWUPDATE_V140.exe`
  (17,559,552 B); firmware BIN/251 `t4018_firm.bin` 16,438,284 B,
  SHA-256 `8be8db7e…00baa3`, plaintext, no compression/encryption/signature.
- Two-stage: 4 KiB miniboot (SRAM 0xa0000000, zero tail 0xDA8–0xFFF,
  600 B) loads main image (file+0x1000) from eMMC LBA 9 to SDRAM
  0x30000000, entry **0x300000cc**, no verification in loader.
- T-Kernel/μITRON, mostly Thumb ARMv6, built-in checker shell
  (uITRON/i2c/spi/Key/sbprc/LEDC/USB/UPDATE/codec/rtc/Tuner/Metronome/
  Guidance). Source tree `t4018_camera`, banner `110908-01`.

## Hardware

- **SoC: NEC/Renesas EMMA Mobile-1 D512** (verified in-binary):
  ARM1176JZF-S ≤500 MHz + SPXK701 DSP, 64 MB in-package Mobile DDR,
  128 KB SRAM. Peripherals incl. clock/PLL 0xc0110000, IRQ 0xc0020000,
  GIO 0xc0050000, CHG 0xc0140000, eMMC/SD 0x50090000, SBPRC SPI0 0xc0120000.
- **Codec: Analog Devices ADAU1761** (verified driver, SigmaDSP
  program loading, 44.1/48/88.2/96 kHz, ALC/limiter/EQ). I2C0 slave
  **0x38** (traced + codec wrapper), 16-bit subaddress, write-only in
  firmware (no ID/PLL-lock polling; fixed delay after PLL write).
  Second I2C0 slave **0x09** (identity unknown): init 0x04=0x80,
  0x11=0x0C, 0x12=0xFF; reg 0x11 RMW enable bits in play/rec paths.
  EMMA DSP `.em1` modules in `B:/system/omf/`.
- **DSP IPC (idsp driver, verified v1.40)**: 3-channel descriptor array
  in BSS at **0x3188b970**, stride 0x68 (+0 ch, +4 tx hdr ptr, +8 rx
  hdr ptr, +0xc/+0x10 tx count/size, +0x14 tx data ptrs, +0x34/+0x38
  rx count/size, +0x3c rx data ptrs, +0x5c queue, +0x64 semaphore;
  literal at 0x30167758 beside IPC trigger 0xC002003C at 0x3016775c;
  channel init FUN_30167e9e, tx trigger FUN_301674d4, ISR FUN_30167ba0
  reads 0xC002C030 / clears via 0xC002005C, bits 0-2 tx-ack, 3-5 rx).
  DSP reset release is a write of 0 to 0xC0110000 (FUN_30167cbe).
  `B:/system/omf/` (omf_config.bin + .em1) is factory content: the
  update package does not carry it and the update engine only copies
  `D:/system/update/omf` -> `B:/system/omf` when staged. Without
  omf_config.bin, OMX_Init fails before any DSP IPC. Emulator images
  populate it via `build_emmc_image.py --device ls100 --omf-dir ...`
  (DM-5 st2 omf files work as a stand-in; DSP execution is HLE).
- **SBPRC sub-processor**: always-on power/charge/key-int/backlight +
  57-pin GPIO expander (phantom 48/24 V, input select, gain, LCD/USB
  reset, LEDs…). Register read/write via **SPI0** (word
  `(reg&0x7F)<<9|data`, read bit 0x100; DM-5 SBPRC is SPI1, LS-100
  LCD is SPI1); part unknown; its firmware is **not** in the update
  package. Traced regs: 0x01 status (bit0 waited-for-1 in
  power-off/suspend), 0x03/0x04 status/card-detect (bit0 active-low,
  verified CARD IN/OUT), 0x05–0x08 GPIO data, 0x0A–0x0D direction,
  0x46/0x47/0x49/0x4C backlight PWM (0x49 duty ramp), 0x52 ADC ctrl,
  0x55 main battery ADC (5-sample average in FUN_3002fa02: <0x5a
  power-off FUN_3002f8f0, <0x86 "Battery low" state; model returns
  0xA0 healthy, inference — 0x80 measured to trigger Battery low),
  0x62 second ADC channel (thresholds in FUN_30073746, not read at
  boot).
- Storage: internal eMMC (4 GB published) + microSD, FAT12/16/32.
  Factory layout: p0 raw firmware LBA 1, 130,945 sectors; B: system
  LBA 131,295, 1,048,353 sectors (FAT16 on hardware); user LBA
  1,187,840 resized to disk. Stock image ends LBA 32,107.
- LCD: colour TFT **176×220** (pinned LS100-UI 2026-12-29: LCDC timing
  struct built at firmware 0x30099a7a — H total/active 194/176,
  V total/active 238/220, sync 6, porch 12; written to LCDC
  0x40270030..0x4c by FUN_3009986c; IMC UI layer at 0x40260300:
  stride 0x160=352 B = 176 RGB565 px, size reg +0x54 = 0x00dc00b0,
  double-buffered bases 0x33944000/0x3396f000). Panel interface
  RGB666, UI layer format RGB565; PWM backlight via SBPRC; published
  2.0" 42×34.5 mm (portrait 176×220 at ~0.19 mm pitch); panel part
  unpinned. Checker layer-test assets (240×320 YUV420, 80×48 RGB666,
  112×84) are generic GEAL test images, not panel size. Boot reaches
  the Time & Date setup screen (first-boot RTC wizard) and waits for
  keys; menus render.
- USB: MSC + audio class + HID, host mode, charging 400/700 mA.
  VID 0x07b4; **PID unknown** (needs `lsusb` on hardware).
  `SBProc` logs `VBUS_DET IN!!` / `VBUS_DET OUT!!` / `ID_GND_IMM` / `ID_FLOAT_IMM`, confirming `SBPRC` reports VBUS/ID transitions. Like DM-5, `0xCC010000` is mapped Device (`0xCC000416`) and stock code clears `0xCC01E200..0xCC01E214` beside `AINT` (`0xC0020000`). The standalone ThreadX OS and QEMU `em1d_udc` model keep `EM1D_USB_UDC_BASE` (`0xCC010000`) and `EM1D_IRQ_USB_UDC` (16) configurable for physical hardware verification.
- RTC: Ricoh R2023 (high confidence), I2C1 slave 0x32, 4-bit register
  pointer in high nibble, regs 0–6 BCD time, reg 0xF bit1 validity.
  Battery LI-50B (published).
- Keys: 5×4 matrix rows GIO 86,108,109,85,111 × cols 7,3,2,8
  active-low, EMMA-direct scan; button names not in firmware.
  F1-analog row85/col7 inferred from DM5 wiring, unconfirmed.
  Power button SBPRC-only; HOLD GIO4.

## Update mechanism (verified)

SCSI E0 0B DeviceID check (LS-100 = 29; DM-5 = 21), copy
`t4018_firm.bin` to `<drive>:\System\Update\`, no PC-side verification,
sleep 2.2 s → E4 00 (volume disappears) → sleep 5 s → E4 03 (device
flashes during call). On-device: divide/mkfs (wipes user recordings;
flag 0x8051 selects divide vs program-only, semantics unknown) →
program at LBA 1 → copy resources. Slot-2 dual-boot image at
LBA 32,769 survives divide (only MBR/BPB/FAT written).

## Dual-boot (port of DM5 design)

Stage-1 stub in miniboot tail (512 B of 600 B), LS1B header at
LBA 32,769, payload 32,770, entry 0x300000cc, checksum fallback to
stock. Builder: `emulator/tools/build_dualboot_image.py --device ls100`.

## Open items

USB PID/LUNs (`lsusb`), trigger-button press test, flag 0x8051,
LCD controller part (geometry/timing pinned 176×220, see above),
SBPRC part/watchdog/interrupt line and reg-1 bit mapping, slave-0x09
identity, BOOT_SEL/SD-boot strapping, C:/D: mapping, version-string
offsets for clone tagging. Board photos would settle several.
(ADAU1761 strap and SBPRC bus/register behaviour pinned by
REPORT-LS100-CODEC trace work.)
