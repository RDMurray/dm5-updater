# DM5 PID finding — which USB PID is mass-storage mode

Checked 2026-11-26 ~21:30 UTC, from the raw firmware bytes in
`~/workspace/agent-trees/run-DM5-B/part2_main.bin` (the `st1_firmware.bin`
split; `part2` starts at firmware offset 0x10000, so fw offsets below are
part2 offset + 0x10000). Answers REPORT-DM5-A §6 open question 2, which
DM5-A left open ("to be pinned: which PID is mass-storage-only vs
composite").

## Answer: PID 0x0240 is the mass-storage mode; 0x0241 is composite

USB descriptor table at fw+0xc640b0 (part2+0xc540b0) holds four
(device descriptor, config-header) pairs:

| Device PID | Config: interfaces | wTotalLength | Reading |
|---|---|---|---|
| 0x0241 | 3 | 0x00c2 (194) | composite |
| **0x0240** | **1** | **0x0020 (32)** | **mass-storage-only** |
| 0x0241 | 1 | 0x0022 (34) | single-interface, not the plain mass-storage layout |
| 0x0241 | 5 | 0x00f2 (242) | composite (its interface descriptors follow at fw+0xc64134: interface 0, 4 EPs, HID class 03) |

The 32-byte total for PID 0x0240 is exact for a bulk-only mass-storage
config: config header (9) + interface descriptor (9) + 2 endpoint
descriptors (7 + 7) = 32. No other combination of one interface fits 32
with the descriptors present in this firmware. The matching interface
template is in the same image at fw+0xd8f670 (part2+0xd7f670):
`09 04 00 00 02 08 06 50 00` — interface 0, 2 endpoints, class 08
(mass storage), subclass 06 (SCSI transparent), protocol 50 (bulk-only).
All descriptors share VID 0x07B4, bcdDevice 0x0100, iManufacturer 1
("OLYMPUS IMAGING CORP."), iProduct 2 ("DIGITAL VOICE RECORDER").

The 34-byte PID 0x0241 single-interface mode is 2 bytes longer than the
plain mass-storage layout, and every other 0x0241 mode is a
multi-interface composite — so 0x0240 is the only mass-storage candidate.

## What this means for the Linux replacement

- Plug the recorder in normally and look for `07b4:0240` in `lsusb` —
  that is the mass-storage mode (block device) the updater's mode-0 path
  targets, and the mode to send `E4 03` to via `sg_raw`.
- `07b4:0241` is a composite mode (audio/HID + storage); not the mode-0
  target.

## Also confirmed (REPORT-DM5-A §6 open question 7)

`part1_vectors.bin` starts with 8 ARM `BL` instructions
(`77 00 00 eb`, `79 01 00 eb`, …) — a standard vector table of branches.
The "0x77 firmware header word" is the reset vector's `BL` to 0x1E4, not
a header field. Confirmed from raw bytes, 2026-11-26.

## DM5-B status at time of writing (~21:30 UTC)

Still running: Ghidra headless analysis of `part2_main.bin` (PID 4917,
~36 min elapsed, ~120% CPU). `import.log` last written 21:20 UTC; the
ARM/Thumb analyzer errors in it are non-fatal noise typical of raw
firmware. No report yet; nothing blocked.
