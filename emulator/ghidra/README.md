# Reproducing the Olympus DM-5 v1.51 Ghidra Project

Everything required to rebuild the 20,708-function `DM5v151` Ghidra project (and regenerate pseudocode, symbol names, and peripheral analysis) from the extracted stock firmware `build/v151/st1/res251.bin` is tracked here:

- **`scripts/RecoverDM5.java`** — splits `boot_image` (`0xA0000000`), `sdram_code` (`0x30000000..0x304316DF`), and `sdram_data` (`0x304316E0+`), seeds entries from TSVs, and iteratively expands decoded direct calls.
- **`scripts/RecoverDM5Switches.java`** — recovers 800 ARM byte-table jump tables via the `switch8_r3` call fixup at `0x3013651C` (`__ARM_common_switch8`).
- **`scripts/ExportDM5.java`** — applies all 177 reviewed symbols from `v151/names.tsv`, annotates update strings/globals, and writes `functions.tsv`, `named-status.tsv`, `instruction-ranges.tsv.gz`, `decompiled-named.c`, and `decompiled-all.c.gz`.
- **`scripts/AnalyzeDM5Peripherals.java`** — extracts MMIO page maps, `tk_def_int` callers, key drivers, and core boot pseudocode into `emulator/docs/generated/`.
- **`v151/find_entries.py`**, **`v151/refine_entries.py`** — Capstone-based entry point discovery and bounded flow-through gap recovery scripts.
- **`v151/*.tsv`** — pre-computed seed tables (`entries.tsv`, `refined-entries.tsv`, `refined-entries-pass2.tsv`, `tail-entries.tsv`), reviewed symbol names (`names.tsv`), and reference coverage summary (`coverage.tsv`).

## Prerequisites

- Extracted stock v1.51 firmware at `build/v151/st1/res251.bin` (SHA-256 `d61c30b2bd1973f9ae43f72286cad16d26bb79fbfaa09bf3d64e9306ebcd640b`; extract using `emulator/tools/extract_firmware.py`).
- **Ghidra 12.1.4+** (tested with 12.1.4 & 12.2) with headless analyzer (`analyzeHeadless` / `AnalyzeHeadless`).
- Optional (only if regenerating the seed TSVs instead of reusing `v151/*.tsv`): Python 3 + `capstone`.

## Rebuild `DM5v151` Project Headless

Example (Linux/WSL; adjust `GHIDRA_HOME` to your install):

```bash
GHIDRA="$GHIDRA_HOME/support/analyzeHeadless"
FW="build/v151/st1/res251.bin"
PROJ="build/ghidra_v151"
SCRIPTS="emulator/ghidra/scripts"
SEEDS="emulator/ghidra/v151"
OUT="build/ghidra_v151_out"
mkdir -p "$PROJ" "$OUT"
cp "$SEEDS/names.tsv" "$OUT/names.tsv"

# 1. Import raw image at 0x2ffff000 (file offset 0x1000 -> SDRAM 0x30000000) and run seed + switch recovery
"$GHIDRA" "$PROJ" DM5v151 \
  -import "$FW" \
  -loader BinaryLoader -loader-baseAddr 0x2ffff000 -processor ARM:LE:32:v7 \
  -noanalysis \
  -scriptPath "$SCRIPTS" \
  -postScript RecoverDM5.java "$SEEDS/entries.tsv" \
  -postScript RecoverDM5.java "$SEEDS/refined-entries.tsv" \
  -postScript RecoverDM5.java "$SEEDS/refined-entries-pass2.tsv" \
  -postScript RecoverDM5.java "$SEEDS/tail-entries.tsv" \
  -postScript RecoverDM5Switches.java \
  -postScript RecoverDM5.java \
  -postScript ExportDM5.java "$OUT"
```

Pass an extra second argument to `ExportDM5.java` (e.g. `inventory-only`) to apply names and regenerate inventory TSVs without re-decompiling all 20,707 functions.

## Re-run Peripheral Analysis (Windows PowerShell)

```powershell
powershell -ExecutionPolicy Bypass -File emulator/ghidra/run_analysis.ps1 -SrcProjDir build/ghidra_v151
```

## Regenerating Seed TSVs from Scratch

```bash
python3 emulator/ghidra/v151/find_entries.py build/v151/st1/res251.bin build/ghidra_v151_out/entries.tsv
python3 emulator/ghidra/v151/refine_entries.py build/v151/st1/res251.bin \
  build/ghidra_v151_out/instruction-ranges.tsv.gz \
  build/ghidra_v151_out/refined-entries.tsv
```
