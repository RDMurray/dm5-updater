# Olympus DM-5 Full-System Emulator

Full-system emulator running the **100% unmodified Olympus DM-5 firmware** (`t2020_firm.bin`, v1.51 primary / v1.30 optional) on a custom **`olympus-dm5`** machine in upstream **QEMU 9.2.0** (`qemu-system-arm`, `-cpu arm1176`), controlled from native Windows Python via an agent-friendly CLI (`dm5ctl`) and a desktop UI (`dm5-ui`) with live 240×320 color LCD, keyboard-mapped buttons, and real-time 44.1 kHz stereo audio (including English Voice Guidance TTS).

See [`docs/dm5-hardware-spec.md`](docs/dm5-hardware-spec.md) for the full Ghidra-verified hardware, RTOS, boot chain, storage layout, audio/DSP, and keypad specification.

## Architecture

- **CPU / SoC:** NEC / Renesas **EMMA Mobile 1-D512** (`ARM1176JZF-S`, ARMv6KZ, VFPv2, full CP15 MMU) running eSOL **eT-Kernel** (T-Kernel 2.0 / μITRON).
- **QEMU Machine ([`qemu/hw/arm/olympus_dm5.c`](qemu/hw/arm/olympus_dm5.c)):**
  - Models AINT (`0xC0020000`), phase-locked 1 ms TI0 OS tick (`0xC0000000`), SMU clocks/PLLs/DSP power domain (`0xC0110000`), MEMC self-refresh (`0x80010730`), `8250_em` UART0–2 (`0x50000000`), I2C0–1 (`0x50030000`/`0x50040000`), SPI0 `sbprc` with card-detect & SPI1–2 (`0xC0120000`/`0xC0130000`/`0x40130000`), SDHI0/1 eMMC (`0x50050000`/`0x50090000`), 30-channel DMAC with 2-deep PCM queues (`0x40090000`), LCDC + IMC 240×320 RGB565 display with 64-bit dirty-frame hashing (`0x40260000`/`0x40270000`), GIO 4×3 keypad matrix with 115 ms minimum tap latch (`0xC0050000`), real-time 44.1 kHz stereo PCM0 audio DMA (`0x400D0000`), and SPXK701 DSP OMF HLE (`OMX.NEC.EL.SRC` resampler + `OMX.NEC.EL.DVM`).
- **Virtual eMMC Image ([`tools/build_emmc_image.py`](tools/build_emmc_image.py)):**
  - Builds a deterministic 288 MiB raw eMMC image (`build/emmc_v151.img`, auto-expanding for larger dual-boot firmware images up to Partition 1's 137,086-sector limit) with raw firmware at LBA 1 and **three MBR FAT32 partitions** matching real DM-5 storage:
    - **Partition 1 (`A:`):** 32 MiB hidden boot/factory partition (`DM5_BOOT`)
    - **Partition 2 (`B:`):** 96 MiB hidden system partition (`DM5_SYS`) with all 284 `st2` assets (`B:/system/omf/`, `alarm/`, `nuance/` TTS & ASR voices, `OL_GUIDE/*/guide.xml`) and factory `B:/system/T2020_def_prm.dat` (defaults to `--model DM-5 --region us` English)
    - **Partition 3 (`C:`):** 128 MiB internal user storage (`OLYMPUS_DM5`) with `RECORDER/FOLDER_A`..`FOLDER_E`, `MUSIC`, `PODCAST`, `AUDIBLE`, `DAISY`, `PICTURE`, `TEXT`, `SCHEDULE`, and `System/Update`
- **Control & Agent CLI ([`control/dm5ctl.py`](control/dm5ctl.py), [`control/dm5_protocol.py`](control/dm5_protocol.py)):**
  - Buffered TCP (`TCP_NODELAY`) bridge to QMP (`:4444`), UART0 debug shell (`:4445`), and the `dm5-ctl` JSON-lines channel (`:4446`), launching QEMU with `-accel tcg,tb-size=256`.
- **Desktop UI & Audio ([`ui/dm5_ui.py`](ui/dm5_ui.py), [`ui/win_audio.py`](ui/win_audio.py), [`ui/keymap.json`](ui/keymap.json)):**
  - Scaled 240×320 dirty-checked LCD viewport, live emulation speed indicator, clickable front-panel buttons + FIFO-queued keyboard input, REC/PLAY LEDs, HOLD/POWER switches, collapsible UART0 debug shell drawer, and zero-dependency real-time Windows `winmm.dll` audio with a 3-chunk (~140 ms) jitter buffer and automatic tail flushing.

## Quick Start

### 1. Extract Stock Firmware & Build the Virtual eMMC Disk Image
```powershell
# Extract res251.bin and st2 assets from the official DM4_5_FWUPDATE_V151.exe installer
python emulator/tools/extract_firmware.py path\to\DM4_5_FWUPDATE_V151.exe -o build/v151

python emulator/tools/build_emmc_image.py `
  --fw build/v151/st1/res251.bin `
  --st2-dir build/v151/st2 `
  --region us --model DM-5 `
  -o build/emmc_v151.img
```
Region options: `us` (US English *Jill*, default), `eu` (UK English *Serena* + 11 European languages), `jp` (Japanese *Kyoko*). Pass `--user-dir <dir>` to pre-populate files onto `C:/`.

### 2. Launch the Desktop UI (`dm5-ui`)
```powershell
python emulator/ui/dm5_ui.py
```
On the very first boot of a newly built `emmc_v151.img`, allow ~10 seconds for the firmware to initialize its `DTBase` folder database on `C:/` (subsequent boots reuse the persisted image and start faster).

By default (matching hardware), `dm5-ui` boots dual-boot **Slot 2 (Folder Mode)** when `build/t2020_firm_folder_mode.bin` and `build/emmc_folder_mode.img` exist (falling back to stock Slot 1 otherwise). To explicitly boot unmodified stock Slot 1 (via `F1` recovery on the dual-boot image):
```powershell
python emulator/ui/dm5_ui.py --slot1
```
You can also pass explicit dual-boot / SD flags (`--slot2`, `--fw`, `--emmc`, `--sd`, `--boot-mode sram`, `--boot-key F1`), or switch between **Slot 1 (Stock)** and **Slot 2 (Folder Mode)** from the `BOOT:` bar inside the UI window (when `dm5-ui` owns the QEMU process).

To attach to an already-running background emulator instead of auto-launching QEMU:
```powershell
python emulator/ui/dm5_ui.py --connect
```

Default keyboard mappings (customizable in [`ui/keymap.json`](ui/keymap.json)):
- **Arrow keys:** D-pad `UP` / `DOWN` / `LEFT` / `RIGHT`
- **Enter / Space:** `OK` (Play / Confirm)
- **Esc / Backspace:** `STOP`
- **R / M / L / E / V:** `REC` / `MENU` / `LIST` / `ERASE` / `VOICE`
- **F1 / F2 / F3:** Function keys
- **+ / -:** Volume Up / Down
- **H / P:** Toggle `HOLD` / `POWER` switches

### 3. Agent / CLI Control (`dm5ctl`)
```powershell
# Launch detached background emulator
python emulator/control/dm5ctl.py start --detach --json

# Query CPU/MMU/LCD/DSP/audio status
python emulator/control/dm5ctl.py status --json

# Send button inputs (e.g. step past Clock Setup -> Voice Guidance -> Main Menu)
python emulator/control/dm5ctl.py key seq "OK,OK" --ms 250 --gap-ms 2000 --json

# Capture live LCD screenshot and 44.1 kHz stereo PCM audio WAV
python emulator/control/dm5ctl.py screen save build/screen.png --json
python emulator/control/dm5ctl.py audio record build/audio.wav --seconds 2 --json

# Run commands on the DM-5 built-in eT-Kernel UART0 debug shell
python emulator/control/dm5ctl.py shell "tsk"

# Open interactive agent/developer console REPL
python emulator/control/dm5ctl.py console

# Shut down the emulator cleanly
python emulator/control/dm5ctl.py stop
```

### 4. Rebuilding QEMU Machine or Re-running Ghidra Analysis
```powershell
# Incremental release (-O3) QEMU rebuild in WSL2 (~20s)
wsl -d Ubuntu -- bash -lc 'sed "s/\x0d$//" /mnt/c/Users/robbie/src/dm5-project/emulator/qemu/sync_and_build.sh | bash'

# Headless Ghidra 12.2 peripheral analysis (operates on build/ghidra_work copy)
# See emulator/ghidra/README.md to rebuild build/ghidra_v151 from build/v151/st1/res251.bin
powershell -ExecutionPolicy Bypass -File emulator/ghidra/run_analysis.ps1
```

### 5. Building & Testing Dual-Boot Firmware Images

The Stage-1 dual-boot builder ([`tools/build_dualboot_image.py`](tools/build_dualboot_image.py)) patches the stock 4 KiB SRAM stub to boot unmodified stock v1.51 from Slot 1 by default or a verified Slot-2 payload (at the 16 MiB offset / `LBA 32,769`) when **`F1`** is held at power-on, with automatic fallback to Slot 1 on any error. **Verified working on a physical Olympus DM-5 flashed via `DM5Updater.exe`.**

```powershell
# Build dual-boot image (Slot 1 = stock v1.51, Slot 2 = cloned v1.51 patched to Ver 1.520)
python emulator/tools/build_dualboot_image.py -o build/t2020_firm_dualboot.bin

# Or package a custom Slot-2 raw SDRAM payload
python emulator/tools/build_dualboot_image.py --slot2-bin path/to/os2.bin -o build/t2020_firm_dualboot.bin

# Build a virtual eMMC image containing the dual-boot firmware and test with boot=sram + F1 held
python emulator/tools/build_emmc_image.py --fw build/t2020_firm_dualboot.bin -o build/emmc_dualboot.img
python emulator/control/dm5ctl.py start --boot sram --emmc build/emmc_dualboot.img --boot-key F1 --detach --json
```

### 6. Running the Automated Test Suite
```powershell
python -m unittest discover -s emulator/tests -v
```
Verifies eMMC 3-partition layout & `DM-5` factory parameters, Stage-1 dual-boot builder & `DM5B` checksums (`test_dualboot.py`), `boot=sram` dual-boot E2E (default Slot 1, `F1`-held Slot 2 `Ver 1.520`, and corrupted Slot-2 fallback in `test_dualboot_e2e.py`), full-system boot with ARMv6 MMU, UART0 debug shell tasks (`USRAPP`/`KEYCNT`/`TTSCNT`), LCD rendering & keypad navigation, and synthesized Nuance TTS speech audio quality via SPXK701 `OMX.NEC.EL.SRC`.

## Olympus LS-100 (branch `ls100`)

Same EMMA Mobile-1 D512 SoC; machine `olympus-ls100` shares the DM-5
machine file via a board config (entry +0xCC, 5x4 key matrix, LCD
resolution unknown — 240x320 placeholder). See
[`docs/ls100-hardware-spec.md`](docs/ls100-hardware-spec.md) and
[`ghidra/ls100/README.md`](ghidra/ls100/README.md).

```sh
python3 emulator/tools/extract_firmware.py --device ls100 LS100_FWUPDATE_V140.exe
python3 emulator/tools/build_emmc_image.py --device ls100
python3 emulator/tools/build_dualboot_image.py --device ls100
qemu-system-arm -M olympus-ls100 -kernel build/ls100/st1/t4018_firm.bin \
  -drive file=build/emmc_ls100.img,if=none,id=emmc,format=raw \
  -append boot=sram -display none -serial stdio -serial null
```

Bus debugging: `-append trace=bus` logs one stderr line per I2C segment
and SPI TX word (codec/SBPRC/RTC inventory; logging only). LS-100 bus
map as traced: ADAU1761 I2C0 slave 0x38 (16-bit subaddress, write-only
in firmware), audio-path slave 0x09 I2C0, Ricoh R2023 RTC I2C1 slave
0x32, SBPRC SPI0, LCD SPI1. DM-5 differs: codec 0x1B I2C0, SBPRC SPI1,
LCD SPI0, same RTC slave.
