# Olympus DM-5 Folder Mode Firmware Overlay

C/ARMv6 overlay linked into a 2 MiB SDRAM carve-out (`0x33600000..0x337FFFFF`) and packaged as **Slot 2** of a fail-safe dual-boot firmware image (`build/t2020_firm_folder_mode.bin`).

- **Normal power-on (default):** Boots **Slot 2** (Folder Mode overlay + low-latency streaming TTS + instant clock-component TTS + Voice-Guide-accessible text editor for New Folder and Rename).
- **Hold `F1` at power-on:** Boots unmodified stock DM-5 v1.51 from **Slot 1** (also automatic fallback if Slot 2 header/checksum verification fails).

## Prerequisites

- **Python 3.8+** (standard library only for extraction & firmware building; `Pillow` only for `dm5-ui` / screenshot capture)
- **LLVM ARM toolchain** on `PATH`: `clang`, `ld.lld`, and `llvm-objcopy`
- **Original Olympus DM-5 v1.51 updater** (`DM4_5_FWUPDATE_V151.exe`, downloadable from the Internet Archive — see `windows-updater/main.cpp` for the archived URL; SHA-256 `222b4850c5c39f50f2e3c6dc198306b47ec246540efbbbefaf978e5fa8198212`)

## Build from a Fresh Clone

1. **Extract stock firmware (`res251.bin`) and optional `st2` system assets** (pure Python stdlib, SHA-256 verified):
   ```powershell
   python emulator/tools/extract_firmware.py path\to\DM4_5_FWUPDATE_V151.exe -o build/v151
   ```
   Pass `--st1-only` if you only want to build the firmware image and don't need `build/v151/st2/` for QEMU emulation.

2. **Compile the overlay and package the dual-boot image:**
   ```powershell
   python firmware_mod/tools/build_mod_image.py -o build/t2020_firm_folder_mode.bin
   ```
   Or build directly from the downloaded installer in a single command:
   ```powershell
   python firmware_mod/tools/build_mod_image.py --installer path\to\DM4_5_FWUPDATE_V151.exe -o build/t2020_firm_folder_mode.bin
   ```

3. **Verify the build:**
   ```powershell
   python -m unittest emulator/tests/test_folder_mode_build.py -v
   ```

4. **Test in QEMU (optional) or flash to hardware:**
   - **QEMU:** Build `build/emmc_folder_mode.img` via `emulator/tools/build_emmc_image.py` (see [`emulator/README.md`](../emulator/README.md)), then run `python emulator/ui/dm5_ui.py` (defaults to Slot 2).
   - **Hardware (Windows):**
     ```powershell
     DM5Updater.exe --update --firmware build\t2020_firm_folder_mode.bin --allow-custom-image --json
     ```
   - **Hardware (Linux):**
     ```sh
     sudo ./linux-updater/dm5-update update --firmware build/t2020_firm_folder_mode.bin --allow-custom-image --mount "/run/media/$USER/DM-5"
     ```
