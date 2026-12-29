# Olympus DM-5 Linux firmware updater

`dm5-update` implements the firmware stage of the Olympus 1.30 and 1.51 Windows installers. It uses Python 3.8 or newer, the standard library, and Linux SCSI generic (`sg`) device nodes. Hardware testing on Fedora verified a 1.51 reflash and a round trip from 1.51 to 1.30 and back to 1.51.

## Usage

Run from the workspace root with the recorder connected in USB mass-storage mode and its FAT volume mounted. Use the host mount namespace and run from a directory outside the recorder. The vendor SCSI commands and unmount operation generally require root. If the SCSI generic device node is missing, load the `sg` module.

```sh
sudo ./linux-updater/dm5-update probe
sudo ./linux-updater/dm5-update probe --mount "/run/media/$USER/DM-5"

sudo ./linux-updater/dm5-update update --firmware \
  build/v151/st1/res251.bin \
  --mount "/run/media/$USER/DM-5"
```

Use the path from `probe` for `--mount`. If more than one recorder matches, supply `--mount` to either subcommand. Probe opens the SCSI node read-only and issues only the identity queries.

The CLI infers the installer version from the image length and SHA-256.

| Installer | Extracted firmware | Bytes | SHA-256 |
| --- | --- | ---: | --- |
| 1.30 | `build/v130/st1/res251.bin` | 14,242,828 | `1a47a53e0913efe23b78a89a48d5458b2b98b2b1455f266c55449b5c786410e9` |
| 1.51 | `build/v151/st1/res251.bin` | 14,619,660 | `d61c30b2bd1973f9ae43f72286cad16d26bb79fbfaa09bf3d64e9306ebcd640b` |

To flash a custom or dual-boot image (such as `build/t2020_firm_dualboot.bin`), pass `--allow-custom-image` with an explicit `--device dm5` or `--device ls100` target model; unknown images without one are refused, as is a recognised stock image whose model conflicts with `--device`. Stock SHA-256 verification remains enforced by default; `--allow-custom-image` logs a warning and still verifies that the image fits within eMMC Partition 1 (`<= 70,188,032` bytes / `137,086` sectors) and contains a valid ARM Stage-1 branch at offset `0x0` and ARM SDRAM reset vector (`0xE59FF018`) at offset `0x1000`:

```sh
sudo ./linux-updater/dm5-update update \
  --firmware build/t2020_firm_dualboot.bin \
  --allow-custom-image --device dm5 \
  --mount "/run/media/$USER/DM-5"
```

Without an explicit mount, 1.30 uses the lowest numeric block device major and minor, with the mount path breaking ties. Version 1.51 uses the smallest partition starting offset and can try a second volume on the same recorder after a staging failure. The updater locks the update run, verifies the temporary copy, and renames it to `System/Update/t2020_firm.bin`. It flushes the filesystem with `syncfs` and cleanly unmounts the recorder's filesystems in the current mount namespace. An already published image can remain on the volume if a later step fails.

Exit 0 from `update` means the recorder returned GOOD for `E4 03`. Confirm the installed version on the recorder after reboot. Exit 1 indicates a failed step or explicit device rejection. Exit 2 during the trigger reports uncertain completion, such as a timeout or a disconnect during submission or completion handling. Review the recorder before repeating an update with uncertain completion. Argument errors also use exit 2 and print usage.

## Command sequence

| Phase | CDB | Transfer | Timeout |
| --- | --- | --- | ---: |
| SCSI identity | `12 00 00 00 FF 00` | 256 bytes in | 2 s |
| Olympus model ID | `E0 0B 00 04 00 00` | 256 bytes in | 2 s |
| Preflight | `E0 02 00 12 00 00`, `E0 00 00 08 00 00`, `E0 01 08 00 00 00` | 256 bytes in each | 2 s each |
| Conditional preflight | `E2 02 00 00 00 00` | None | 2 s |
| Prepare | `E4 00 00 00 00 00 00 00 00 00 00 00` | 256 bytes in | 2 s |
| Start | `E4 03 00 00 00 00 00 00 00 00 00 00` | None | 300 s |

Mounted FAT roots must map through a USB mass-storage interface to VID `07b4` and PID `0240` or `0241`. INQUIRY bytes 8–14 must give `OLYMPUS` and the first four bytes of the model response must give big-endian `0x00000015`. The conditional command runs during an update when the successful `E0 01` response has `03` at zero-based offset 2. The input buffer sizes shown above are allocation sizes. The updater checks that responses contain the bytes needed for each step.

The Linux equivalent of the Windows `GetVolumeInformationA` poll is a one-block SCSI read at the selected volume's starting LBA. The updater calculates the LBA from the sysfs partition offset in 512-byte sectors and the disk's logical block size. It sends READ(10), or READ(16) for a larger LBA, through `SG_IO` so the request bypasses the host page cache. It first sets Force Unit Access (FUA) to request a read from the medium. If the recorder reports INVALID FIELD IN CDB for that baseline, the updater establishes its baseline without FUA using the same raw SCSI path, which still bypasses the host page cache. A complete baseline read must succeed before unmounting. `E4 00` must return GOOD. The tested recorder returned GOOD with an empty payload. The same read command on the same open handle must then return CHECK CONDITION with valid current NOT READY sense on one of at most three reads. A still-readable volume, an ambiguous response, or a vanished handle stops the sequence before the trigger. [Linux SCSI interfaces guide](https://docs.kernel.org/6.18/driver-api/scsi.html)

The updater waits 2.2 s after staging and unmounting, then 200 ms for the Windows wizard transition. After the readiness check, it waits 2 s before `E4 03` and 2 s after the trigger step. It retries only SG requests that failed before submission, up to ten attempts spaced by 10 ms. It uses the same open SCSI handle for the baseline read, prepare, readiness reads, and start. [Linux sg driver](https://github.com/torvalds/linux/blob/v6.18/drivers/scsi/sg.c)

### Corrections from the Windows disassembly

Addresses below are virtual addresses in the extracted PE32 binaries. The command rows give the instruction writing the opcode. The timing rows give the immediate pushed for each sleep.

| Evidence | 1.30 | 1.51 |
| --- | --- | --- |
| Discovery core | `0x40f630` | `0x40faa0` |
| INQUIRY CDB | `0x40f936` | `0x40fe26` |
| Model ID CDB | `0x40fa62` | `0x40ff52` |
| `E0 02` CDB | `0x41087d` | `0x410f4d` |
| `E0 00` CDB | `0x410a33` | `0x411103` |
| `E0 01` CDB | `0x410605` | `0x410af5` |
| `E2 02` CDB | `0x4104fc` | `0x4109ec` |
| Prepare and start command routines | `0x40fc20`, `0x40fff0` | `0x410110`, `0x4104e0` |
| Prepare wrapper and volume poll | `0x410d60` | `0x411430` |
| DM-5 copy and trigger path | `0x411130` | `0x411e60` |
| Post-copy and transition sleeps | `0x411606`, `0x41164a` | `0x4124ab`, `0x41250d` |
| Two-second sleeps around start | `0x41169c`, `0x4116c0` | `0x41255f`, `0x412585` |

- The six-byte `E0 0B 00 04 00 00` model check supersedes the earlier `E0 BE 00 40` discovery entry. Both Windows versions check model ID `0x15`.
- The approved trace adds the three preflight queries and the conditional call missing from the earlier reports. Windows swaps the first two bytes of the `E0 01` response. The third byte used for the branch is unchanged.
- The 1.51 worker at `0x414690` calls the DM-5 two-volume path at `0x41487b` with the zero selector established by the constructor. That path retains the 1.30 two-second waits. The five-second waits at `0x411d6c` and `0x411d90` belong to the other 1.51 path at `0x411800`. The 1.51 disk extents helper at `0x410b90` supplies the starting-offset value.

Extract `res251.bin` from the official Windows updater EXE using `python emulator/tools/extract_firmware.py <installer.exe> -o build/v151`.

## Verification

Run from the workspace root. The tests use the extracted firmware images, fake mountinfo and sysfs, and a fake SG ioctl that checks the actual header from the command-line path. The staging and hash verification run on temporary directories.

```sh
PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=linux-updater \
  python3 -m unittest discover -s linux-updater/tests -v
```

For a hardware validation run, start a usbmon capture on the recorder's USB bus before probing or updating. With debugfs mounted and usbmon enabled, the kernel exposes a text capture at `/sys/kernel/debug/usb/usbmon/Nu`, where `N` is the recorder's bus number. A binary capture from `/dev/usbmonN` allows inspection of the full response payloads. [Kernel usbmon guide](https://docs.kernel.org/usb/usbmon.html)

Check the six-byte model query and response, record the `E4 00` status and payload, and compare the LUN, LBA, and status of the baseline and readiness reads. Correlate with a host syscall trace of `openat`, `ioctl`, and `close` to verify the handle used for both reads and both `E4` commands. Record the `E4 03` result and confirm the installed firmware version on the recorder after reboot before claiming end-to-end support.

The first Fedora hardware trial found the automounted FAT partition on LUN 0. The USB capture confirmed the six-byte model query and showed the recorder reporting `Ver 1.51` before staging. The recorder rejected the FUA read with sense `05/24/00` and returned the full block when FUA was cleared. After a clean unmount, `E4 00` returned GOOD with all 256 bytes residual. A later diagnostic read on a reopened handle returned current NOT READY with sense `02/3A/00`.

A second recorder, also on 1.51, completed the full reflash path. The single-block read on LUN 0 succeeded before unmount and returned current NOT READY on the same handle after `E4 00`. The USB capture confirmed `E4 03` returned GOOD about four seconds after submission. The recorder then disconnected and re-enumerated on the same USB port about ten seconds later. Fedora mounted the FAT volume again, and a read-only `E0 02` query confirmed `Ver 1.51`.

The same recorder subsequently downgraded from 1.51 to 1.30 and upgraded back to 1.51. The USB capture recorded GOOD for `E4 03` in both directions, after 4.6 seconds for 1.30 and 3.9 seconds for 1.51. The recorder re-enumerated and Fedora remounted it after each flash. Separate `E0 02` queries after the two reboots reported `Ver 1.30` and `Ver 1.51`, respectively.

## Olympus LS-100

The same application handles the LS-100 (E0 0B DeviceID 29; DM-5 is 21).
Stock LS-100 v1.40 (`t4018_firm.bin`, 16,438,284 B, SHA-256
`8be8db7e95d83dd65db5b75323a2a1165bfe4de945bfc69aa646fecd1700baa3`) is
recognised by hash; custom/dual-boot images need
`--device ls100 --allow-custom-image` (cap 67,043,840 B). LS-100 USB PID
is unknown, so any Olympus mass-storage volume is probed and gated by
DeviceID; firmware/recorder mismatch is refused before staging.
Not yet hardware-tested on an LS-100.
