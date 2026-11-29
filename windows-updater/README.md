# Olympus DM-5 Windows firmware updater

This is a separate native 64-bit Windows 10/11 firmware-stage updater. It does not use Python or run the old Olympus updater. The executable is built with the C++ runtime statically linked and uses Windows system libraries. The application requests administrator access for disk and SCSI operations.

**Hardware status:** The protocol was validated with the Linux updater, but this Windows implementation has not yet been validated with a physical recorder. Treat it as experimental until a Windows hardware test confirms the full update and reappearance sequence.

## Use

1. Charge the DM-5, connect it in USB mass-storage mode, close programs accessing it, and start `DM5Updater.exe`. Approve the administrator prompt.
2. Select the recorder and firmware. Version 1.51 is downloaded from the archived Olympus installer on first use. For 1.30, use Browse to select the original Olympus installer or extracted firmware image. A verified cached image can be reused later.
3. Select Update firmware and confirm. Keep the recorder connected and powered. The updater verifies the image, stages it, sends the update commands, waits up to five minutes for the same recorder to return, and checks the reported version.
4. Read the final status. If completion is uncertain, the device does not return, or the reported version differs, check the recorder before trying again. A staged firmware file may remain on the recorder after a failure.

The firmware cache is `%LOCALAPPDATA%\DM5Updater`. The application verifies the SHA-256 and length of each installer and firmware image before use. Firmware 1.51 is downloaded from the 2021-03-23 Internet Archive capture listed in `agent-trees/REPORT-DM5-F.md`. The archive must be available for the first download. Version 1.30 has no researched archive download and must be supplied locally on first use. This tool does not install the separate Olympus stage-two content files.

## Build and test

With a 64-bit MinGW-w64 toolchain and CMake installed:

```powershell
cmake -S windows-updater -B windows-updater/build -G 'MinGW Makefiles'
cmake --build windows-updater/build --config Release
windows-updater/build/dm5-tests.exe agent-trees/run-DM5-F/downloads/DM4_5_FWUPDATE_V151.exe dm5-analysis/DM3_5_FWUPDATE_V130.exe
```

The test uses the locally held original installers and checks nested resource extraction, firmware hashes, corrupt-image rejection, and SCSI read command construction. The GUI executable is `windows-updater/build/DM5Updater.exe`. This test does not simulate or exercise the Windows disk, SCSI, download, GUI, or reconnect paths; these still require targeted tests and hardware validation.
