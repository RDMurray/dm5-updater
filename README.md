# Olympus DM-5 firmware updater

The official Olympus DM-5 firmware installer no longer works on recent Windows versions. This standalone updater installs firmware on the DM-5 voice recorder over USB on 64-bit Windows 10 and 11. There’s no installer to run.

[Download DM5Updater.exe](https://github.com/RDMurray/dm5-updater/releases/latest/download/DM5Updater.exe) · [Latest release](https://github.com/RDMurray/dm5-updater/releases/latest)

Charge the recorder and connect it in USB mass-storage mode. Run `DM5Updater.exe`, approve the administrator prompt, and select the recorder and firmware. The app downloads DM-5 firmware 1.51 and LS-100 firmware 1.40 on first use (the LS-100 installer from its preserved copy on archive.org, since Olympus no longer offers it; the download is verified against the known SHA-256 hashes before use). For DM-5 1.30, supply the original Olympus installer or extracted firmware image. For custom or dual-boot images, select **Custom image for DM-5 (advanced)** or **Custom image for LS-100 (advanced)** — the target model is explicit, and the image must fit that model’s Partition 1 — and confirm the warning prompt. Keep the recorder connected until the update finishes.

The updater handles the firmware stage only.

### Windows CLI mode

`DM5Updater.exe` also supports non-interactive CLI control (from an elevated shell) for scripting and automation:

```powershell
# Detect connected Olympus DM-5 recorders
DM5Updater.exe --probe --json

# Flash stock 1.51 or 1.30
DM5Updater.exe --update --version 1.51 --json

# Flash a custom or dual-boot image (opt-in; --device names the target model,
# and that model's Partition 1 size & ARM header checks are enforced)
DM5Updater.exe --update --firmware build\t2020_firm_dualboot.bin --allow-custom-image --device dm5 --json
```

Optional flags: `--drive X:` (select a specific drive when multiple recorders are attached), `--version 1.51|1.30|ls100-1.40|custom`, `--device dm5|ls100` (required for custom images), `--help`.

## Dual-Boot (Hardware Verified)

A fail-safe **Stage-1 dual-boot bootloader** (`emulator/tools/build_dualboot_image.py`) fits inside the unused 596-byte tail (`0x0DAC–0x0FFF`) of the stock 4 KiB SRAM stub and stores a second OS image in the upper half of internal eMMC Partition 1 (starting at the 16 MiB boundary, `LBA 32,769`, leaving ~51 MiB available before `B:`):

- **Normal power-on (no button held):** Boots unmodified stock DM-5 v1.51 from Slot 1 (`LBA 9`).
- **Hold `F1` (left soft key) at power-on:** Loads and checksum-verifies Slot 2 (`DM5B` header at `LBA 32,769`, payload at `LBA 32,770`) into SDRAM. Any header, bounds, or checksum error automatically falls back to stock Slot 1.
- **Hardware status:** **Verified working on a physical Olympus DM-5** flashed over USB using `DM5Updater.exe` (both default Slot-1 stock v1.51 boot and `F1`-held Slot-2 `Ver 1.520` boot confirmed on device, as well as full-system `boot=sram` emulation in QEMU).

See [`emulator/README.md`](emulator/README.md) for building and testing dual-boot images and [`emulator/docs/dm5-hardware-spec.md`](emulator/docs/dm5-hardware-spec.md) for the Stage-1 layout and hardware specification.

## Linux Updater & Emulator

- **Folder Mode overlay:** See [`firmware_mod/README.md`](firmware_mod/README.md) for extracting the stock installer and building the Slot-2 Folder Mode dual-boot image (`build/t2020_firm_folder_mode.bin`).
- **Linux updater:** See [`linux-updater/README.md`](linux-updater/README.md) for the Python `SG_IO` CLI updater (`dm5-update`, including `--allow-custom-image`).
- **QEMU emulator:** See [`emulator/README.md`](emulator/README.md) for the QEMU-based full-system Olympus DM-5 emulator (unmodified & dual-boot firmware, live LCD, keyboard-mapped controls, real-time audio / Voice Guidance TTS, and agent CLI) and [`emulator/docs/dm5-hardware-spec.md`](emulator/docs/dm5-hardware-spec.md) for the hardware, RTOS, and storage specification.

## License

Original code in this repository is licensed under the **MIT License**; however, the project as a whole (and compiled Folder Mode firmware images linking vendored Rockbox `lib/rbcodec` decoders) is covered by the **GNU General Public License, Version 2 (GPLv2)**. See [`LICENSE.md`](LICENSE.md) for full details.
