# Olympus DM-5 firmware 1.51 decompilation

The recorder’s ARM/Thumb firmware contains an `UPDATE` task that uses one T-Kernel event flag for programming requests and a second for completion. The task implements the handoff from the eMMC update routine to the firmware file reader and storage driver. This resolves the receiving-task question left open in the earlier recorder analysis.

## Image and memory map

The input is `build/v151/st1/res251.bin`, installed as `t2020_firm.bin` by the 1.51 updater. It is 14,619,660 bytes and has SHA-256 `d61c30b2bd1973f9ae43f72286cad16d26bb79fbfaa09bf3d64e9306ebcd640b`.

| File offsets | Analysis addresses | Contents |
|---|---|---|
| `0x000000–0x000fff` | `0xa0000000–0xa0000fff` | ARM startup code, literals, and padding |
| `0x001000–0x4326df` | `0x30000000–0x304316df` | ARM/Thumb code with inline strings, literals, and jump tables |
| `0x4326e0–0xdf040b` | `0x304316e0–0x30df040b` | Remaining mapped image data |

The SDRAM vector table starts at file offset `0x1000`. Its first literal is `0x300000e0`, which resolves to the reset stub at file offset `0x10e0`. The SVC literal `0x300a1ffc` resolves to the ARM exception handler at file offset `0x0a2ffc`. The UPDATE task descriptor supplies a Thumb pointer that resolves under the same mapping. The startup block uses `0xa0000000` as its analysis address because the startup code loads `0xa0000078` as a code-copy address. The exact reset-time aliases and the transfer from the boot loader into the loaded image remain provisional.

## Firmware programming path

| SDRAM address | File offset | Ghidra name | Evidence |
|---|---|---|---|
| `0x301c663e` | `0x1c763e` | `emmc_boot_update` | eMMC boot diagnostics and an explicit call to `request_program_update(4)` |
| `0x30035118` | `0x036118` | `request_program_update` | Sets the request flag and waits for the completion flag |
| `0x3003a964` | `0x03b964` | `init_update_worker_creates_flags` | Creates two event flags and starts the task in the UPDATE descriptor |
| `0x3003a48a` | `0x03b48a` | `update_worker_task` | Entry `0x3003a48b` in the UPDATE descriptor, with the low bit selecting Thumb |
| `0x3003a008` | `0x03b008` | `program_firmware_file` | Opens the event-4 path and passes the buffered contents to the storage driver |
| `0x300361e2` | `0x0371e2` | `mmcDriverFileIf` | Receives the storage request structure from the programming routine |

At file offset `0x1c76b6`, the eMMC update routine calls `request_program_update(4)`. That routine sets the flag whose ID is stored at `0x30da8e7c` and waits on the separate completion flag at `0x30da8e80`. The two wrappers load SVC function codes `0x80340200` and `0x80360500`, the published codes for `tk_set_flg` and `tk_wai_flg`. [TRON Forum T-Kernel function codes](https://github.com/tron-forum/tkernel_2/blob/5778f619bdb354443551888dc2e9aa191e684da8/include/sys/svc/tkfncd.h)

The worker waits for requests on the first flag. Event value `4` selects `D:/system/update/t2020_firm.bin`. It enters the filesystem preparation and programming sequence, then sets the completion flag to `1` on success or `2` after the retry loop fails. The file programming routine reads at most 1 MiB per iteration, converts the byte count to a count of 512-byte blocks, and calls `mmcDriverFileIf`. Its file loop checks I/O results. Image authentication behavior below that call and during boot remains unresolved.

The file-copy routine at `0x301c61b8` separately copies update files and calls `ensure_update_destination_dirs` at `0x301c60d8`. The teardown routine used by `emmc_boot_update` is at `0x301c6082`. The directory helper and teardown have different callers and side effects.

## Coverage and artifacts

| Pass | Functions | Decoded bytes in the SDRAM code region |
|---|---:|---:|
| Direct calls, pointers, and adjacent returns | 18,922 | 3,615,324 |
| Bounded flow through gaps and corroborated pointer runs | 20,337 | 3,699,002 |
| Repeat gap and pointer search | 20,385 | 3,699,706 |
| Compiler jump tables and newly visible calls | 20,700 | 3,776,950 |
| Final mapping and ARM code tail | 20,708 | 3,777,678 |

The saved project contains 20,708 functions and 177 reviewed names, including 70 T-Kernel wrappers matched by service code. Ghidra produced pseudocode for 20,707 functions. The archive includes assembly for the remaining function at `0x3003781c` after a decompiler process error.

The final SDRAM region spans 4,396,768 bytes and includes embedded data. Ghidra decoded 85.92% of this region, of which 3,777,646 bytes belong to recovered functions. Its decoded-byte percentage measures the mapped region, with no known total for executable bytes alone. The recovery scripts use call targets, pointer runs, and code with a bounded, matching stack frame. Indirect dispatch and unresolved data references still affect some function boundaries. Ghidra 12.1.4 decodes the image with the mixed ARM/Thumb v7 language definition.

The switch pass uses the compiler's byte-table helper at `0x3013651c`. Recovery of 800 tables restored storage-driver and application control flow. The storage driver's table starts at `0x3003624e` and has seven indexed slots plus a default. Ghidra shows the restored cases by offset into the function.

- **Ghidra project reproduction:** See [`emulator/ghidra/README.md`](../../ghidra/README.md) to rebuild `DM5v151.gpr` and regenerate `decompiled-named.c`, `decompiled-all.c.gz`, `functions.tsv`, and `instruction-ranges.tsv.gz` from `build/v151/st1/res251.bin`.
- [Naming evidence](../../ghidra/v151/names.tsv) records the evidence behind each applied symbol. [Coverage by memory block](../../ghidra/v151/coverage.tsv) and the seed tables under [`emulator/ghidra/v151/`](../../ghidra/v151/) provide the reproducible recovery inputs.

This analysis covers the recorder binary from the first update stage. The second stage carries filesystem content. [1.51 installer inventory](REPORT-DM5-F.md)

The host-side Windows updater and its SCSI trigger are covered in the earlier analysis. The recorder-side USB handler that reaches the eMMC update code remains unidentified. [1.51 Windows updater analysis](REPORT-DM5-G.md)
