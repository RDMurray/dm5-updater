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
  program loading, 44.1/48/88.2/96 kHz, ALC/limiter/EQ). I2C strap
  (0x38–0x3b) unpinned. EMMA DSP `.em1` modules in `B:/system/omf/`.
- **SBPRC sub-processor**: always-on power/charge/key-int/backlight +
  57-pin GPIO expander (phantom 48/24 V, input select, gain, LCD/USB
  reset, LEDs…). Register read/write via SPI0; part unknown; its
  firmware is **not** in the update package.
- Storage: internal eMMC (4 GB published) + microSD, FAT12/16/32.
  Factory layout: p0 raw firmware LBA 1, 130,945 sectors; B: system
  LBA 131,295, 1,048,353 sectors (FAT16 on hardware); user LBA
  1,187,840 resized to disk. Stock image ends LBA 32,107.
- LCD: colour TFT, RGB666 layers, PWM backlight via SBPRC; published
  2.0" 42×34.5 mm; resolution/panel part unpinned.
- USB: MSC + audio class + HID, host mode, charging 400/700 mA.
  VID 0x07b4; **PID unknown** (needs `lsusb` on hardware).
- RTC: Ricoh R2023 (high confidence). Battery LI-50B (published).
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
LCD resolution/controller, SBPRC part/protocol/watchdog, ADAU1761
I2C strap, BOOT_SEL/SD-boot strapping, C:/D: mapping, version-string
offsets for clone tagging. Board photos would settle several.
