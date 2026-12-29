# Reproducing the Olympus LS-100 v1.40 Ghidra analysis

Checked in: scripts, seed tables, reviewed names, coverage summary, RE
reports (`emulator/docs/re/REPORT-LS100-A.md`, `REPORT-LS100-B.md`).
Not checked in (reproducible, gitignored): Ghidra project databases and
decompiled output trees.

## Inputs

- Extracted stock firmware `build/ls100/st1/t4018_firm.bin`
  (16,438,284 B, SHA-256
  `8be8db7e95d83dd65db5b75323a2a1165bfe4de945bfc69aa646fecd1700baa3`;
  extract with
  `python3 emulator/tools/extract_firmware.py --device ls100 LS100_FWUPDATE_V140.exe`).
- Ghidra 12.2 headless (used for LS100-A), JDK 25.
  Lessons: `GHIDRA_HEADLESS_MAXMEM=4G`, `-analysisTimeoutPerFile 1800`,
  project directory must pre-exist.

## Layout

- `scripts/DecompileRange.java` — decompile every function in a range,
  one `<addr>.c` per function plus `_summary.txt` (OK/FAIL with cause).
- `scripts/MakeFuncs.java` — disassemble + create functions at seed addrs.
- `entries.tsv` — 7,979 main-image function entries recovered by LS100-A
  (mode column is nominal; Thumb/ARM is per-function in the project).
- `names.tsv` — reviewed symbol names with evidence.
- `coverage.tsv` — function/decompile counts: main 7,979/8,073,
  miniboot 17/17, updater 3,161/3,161.

## Rebuild (main image)

```bash
GHIDRA="$GHIDRA_HOME/support/analyzeHeadless"
FW="build/ls100/st1/t4018_firm.bin"
# main.bin = firmware[0x1000:], loaded at SDRAM 0x30000000, entry 0x300000cc
tail -c +4097 "$FW" > build/ls100/main.bin
mkdir -p build/ghidra_ls100 build/ghidra_ls100_out
"$GHIDRA" build/ghidra_ls100 LS100A \
  -import build/ls100/main.bin \
  -loader BinaryLoader -loader-baseAddr 0x30000000 \
  -processor ARM:LE:32:v6 \
  -scriptPath emulator/ghidra/ls100/scripts \
  -postScript DecompileRange.java 30000000 30fac40c build/ghidra_ls100_out
```

Miniboot is firmware[0:0x1000] at SRAM 0xa0000000 (ARM); updater is the
PE32 exe imported normally.

Honesty note: LS100-A produced the original project/decompilation
(2026-12-29); the seed tables here were derived from that output.
The rebuild commands above mirror the LS100-A method but were not
re-run end-to-end from scratch in LS100-C; treat exact function counts
as LS100-A results until a clean re-run confirms them.
