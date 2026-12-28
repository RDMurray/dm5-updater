# Olympus DM-5 firmware updater

The official Olympus DM-5 firmware installer no longer works on recent Windows versions. This standalone updater installs firmware on the DM-5 voice recorder over USB on 64-bit Windows 10 and 11. There’s no installer to run.

[Download DM5Updater.exe](https://github.com/RDMurray/dm5-updater/releases/latest/download/DM5Updater.exe) · [Latest release](https://github.com/RDMurray/dm5-updater/releases/latest)

Charge the recorder and connect it in USB mass-storage mode. Run `DM5Updater.exe`, approve the administrator prompt, and select the recorder and firmware. The app downloads firmware 1.51 on first use. For 1.30, supply the original Olympus installer or extracted firmware image. Keep the recorder connected until the update finishes.

The updater handles the firmware stage only.

## Emulator

See [`emulator/README.md`](emulator/README.md) for the QEMU-based full-system Olympus DM-5 emulator (unmodified firmware, live LCD, keyboard-mapped controls, real-time audio / Voice Guidance TTS, and agent CLI) and [`emulator/docs/dm5-hardware-spec.md`](emulator/docs/dm5-hardware-spec.md) for the hardware, RTOS, and storage specification.
