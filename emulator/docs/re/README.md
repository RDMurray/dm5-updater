# Archival Reverse-Engineering Reports

These reports preserve the original reverse-engineering investigation trail for the Olympus DM-5 firmware and Windows/Linux updaters.

For current, consolidated specifications, see:
- [`../dm5-hardware-spec.md`](../dm5-hardware-spec.md) — Hardware, RTOS, boot chain, dual-boot Stage-1, storage, audio/DSP, and keypad specification.
- [`../dm5-folder-mode-re-blueprint.md`](../dm5-folder-mode-re-blueprint.md) — DM-5 v1.51 Folder Mode RE findings and C overlay SDK blueprint.
- [`../../ghidra/README.md`](../../ghidra/README.md) — Reproducing the `DM5v151` Ghidra project from `build/v151/st1/res251.bin`.

## Reports

| File | Scope |
|---|---|
| [`REPORT-DM5-V151.md`](REPORT-DM5-V151.md) | Canonical v1.51 decompilation, `UPDATE` task, memory map, and coverage (updated to tracked paths) |
| [`REPORT-DM5-G.md`](REPORT-DM5-G.md) | v1.51 vs. v1.30 Windows updater trigger comparison |
| [`REPORT-DM5-F.md`](REPORT-DM5-F.md) | Surviving Olympus DM-series firmware updater inventory (archive.org sources) |
| [`REPORT-DM5-E.md`](REPORT-DM5-E.md) | Update mechanism specification |
| [`REPORT-DM5-D.md`](REPORT-DM5-D.md) | Load base, MMU, and string addressing analysis |
| [`REPORT-DM5-C.md`](REPORT-DM5-C.md) | DSS audio crypto vs. plaintext firmware image verification |
| [`REPORT-DM5-B.md`](REPORT-DM5-B.md) | Device-side update engine analysis (v1.30) |
| [`REPORT-DM5-A.md`](REPORT-DM5-A.md) | Initial Windows updater RE (v1.30) |
| [`DM5-PID-FINDING.md`](DM5-PID-FINDING.md) | USB mass-storage PID (`0240`/`0241`) finding |
| [`REPORT-LS100-A.md`](REPORT-LS100-A.md) | LS-100 v1.40 carve, hardware ID (EMMA D512, ADAU1761, SBPRC), update mechanism |
| [`REPORT-LS100-B.md`](REPORT-LS100-B.md) | DM5 dual-boot portability to LS-100 (miniboot gap, partitions, key matrix) |

> Note: Historical `REPORT-DM5-A..G.md` and `DM5-PID-FINDING.md` retain original `agent-trees/run-DM5-*` provenance references verbatim; use `emulator/tools/extract_firmware.py` and `emulator/ghidra/README.md` for current tracked locations.
