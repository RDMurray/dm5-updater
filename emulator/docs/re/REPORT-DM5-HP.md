# DM-5 headphone socket: software detection and speaker cut-off

Agent DM5-HP, 2026-12-29. Read-only analysis; nothing patched, flashed,
committed or pushed.

## Verdict

**Yes — the DM-5 headphone socket is controlled in software. Proven in
code (v1.51 firmware):**

1. **Insertion is detected in software.** A T-Kernel cyclic handler polls
   SoC GPIO pin **GIO 4** (and GIO 6 for the microphone jack). GIO 4 high
   = headphones inserted. The debounced result becomes bit 0 of a status
   word delivered to a system task, which stores it as the audio output
   destination state and reroutes the codec.
2. **Speaker cut-off is done in software, not (only) by a mechanical
   socket contact.** On insertion the firmware rewrites the codec power
   register so the class-D speaker outputs are powered down and the
   headphone outputs powered up, switches the volume control to the
   headphone volume registers, changes output mixer settings, and (in
   record-monitor mode) unmutes the DAC only for the headphone
   destination. Removal reverses all of this.
3. **The codec's own hardware jack-detect is not used.** The codec is a
   Wolfson WM8960-family part (exact variant open, see below) whose
   datasheet jack-detect switch is enabled by HPSWEN in R24; the
   firmware only ever writes R24 with HPSWEN = 0 and never writes R48
   (HPSEL/GPIO select) at all. Detection is the SoC GPIO poll above.
4. **Software could override it.** Because destination is a single
   state variable fed by one GPIO scan, a patch could force either
   destination, or enable speaker and headphone outputs together in the
   codec power register — subject to one open hardware question: whether
   the socket also has a mechanical contact in series with the speaker
   (firmware cannot prove a negative about board wiring). Analysis only;
   details in §6.

One correction falls out of this: the existing hardware spec / QEMU
model identify GIO 4 as the HOLD switch. In the v1.51 binary GIO 4's
only reader is the jack scan and its state drives audio destination, so
that identification is wrong or at best incomplete (§7). This report
does not edit the spec.

## 1. Material and method

- Firmware: DM-5 v1.51 `res251.bin` at
  `~/workspace/agent-trees/run-DM5-F/downloads/v151_extracted/st1_extracted/res251.bin`,
  SHA-256 `d61c30b2bd1973f9ae43f72286cad16d26bb79fbfaa09bf3d64e9306ebcd640b`
  (re-verified 2026-12-29). Plaintext, load base `0x30000000`, mostly
  Thumb, T-Kernel.
- Full Ghidra 12.2 decompilation built for this investigation
  (20,683 / 20,708 functions decompiled; import base `0x2ffff000`,
  `ARM:LE:32:v7`, repo seed TSVs under
  `~/workspace/dm5-updater/emulator/ghidra/`). Scratch export was in
  `/tmp/dm5hp/` (ephemeral; rebuild from the repo recipe + binary above
  if gone). All addresses below are v1.51 virtual addresses.
- DM-5 v1.30 binary (`~/workspace/dm5-updater/build/v130/st1/res251.bin`)
  was string-checked only; the code trace is v1.51. Neither binary
  contains `headphone` / `earphone` / `jack` strings — string absence
  was not used as evidence either way.
- Codec register writes were enumerated by collecting every call site
  of the codec write wrapper `FUN_3016053a` in the decompiled output
  and resolving literal-pool arguments. Holes in that enumeration:
  a few computed arguments (input-volume writes `uVar|0x100` /
  `uVar|0x300`, i.e. R0/R1), and the factory checker shell, which can
  write arbitrary codec registers manually (`codec, write`) but is not
  part of normal operation. No other I2C path to the codec was found;
  the wrapper is the only normal-operation writer.
- Web sources, graded: WM8960 datasheet (vendor document, mechanism
  reference only — it does not prove the DM-5 contains this exact part),
  https://mirrors.andahammer.com/friendlyelec/Documents/Boards/Datasheets/WM8960_Rev4.0.pdf ;
  DM-5 manual mirrors (secondary copies; behaviour statements only, not
  mechanism),
  https://www.manualshelf.com/manual/olympus/microcassette-recorder-dm-5/user-s-manual-english/page-48.html
  and https://www.manualsdir.com/manuals/483049/olympus-dm-5.html?page=180 .
  The manual says the speaker is switched off when an earphone is used
  and that recording can be monitored through the EAR jack — consistent
  with, but not evidence for, the mechanism traced below.
- LS-100 facts were not imported. The LS-100's ADAU1761 codec is a
  different part; everything below is from the DM-5 binary.

## 2. Detection: GPIO poll, proven

### 2.1 The scan

`FUN_3002ee9c` is the jack scan. It reads two SoC GPIO pins via
`FUN_3012ebac(pin)` (GIO read; GIO block at `0xC0050000`):

- **Bit 0 ← GIO 4, non-inverted.** Each sample shifts into a history
  word at `0x30da9130+8`. With the configured sample count of 2
  (mask `0b11`), bit 0 is set if *either* of the last two samples was
  high, and cleared only when *both* were low. Debounce is therefore
  asymmetric: insertion registers on the first high sample, removal
  needs two consecutive low samples.
- **Bit 1 ← GIO 6, inverted** (low = inserted), same shift-register
  scheme, with an extra gate: in one operating mode (selected by
  `FUN_30132512()` / `FUN_30142006()`, exact mode meanings not traced)
  bit 1 is additionally ANDed with a read of GIO 32. Bit 1 is the
  external-microphone jack state (§5).

GIO 4 has exactly one reader in the whole decompiled binary: this scan.
That, plus what bit 0 drives (§3), is what identifies GIO 4 as the EAR
jack switch input rather than HOLD.

### 2.2 Polling period and delivery

- The scan runs from cyclic handler `FUN_3002efb2`, registered by
  `FUN_3002e9da` → `FUN_30034026(period)` → `tk_cre_cyc`, handler
  pointer `0x3002efb3` in the literal pool at `0x3003417c`.
- Period comes from the scan config struct at `0x30f7dd38`,
  initialised by `FUN_3002ec94` to fields `{0x32, 2, 10, 1, 0}`:
  period 50, debounce samples 2. T-Kernel cyclic periods are in
  milliseconds, so this is a **50 ms poll** (unit inferred from
  T-Kernel convention; the value 50 is proven). Worst-case insertion
  latency is therefore about one poll plus task scheduling; removal
  about two polls.
- On any change, `FUN_3002efb2` posts
  `scan_bits | 0x80000000 | *(uint *)0x30da901c` on flag channel 8 via
  `FUN_30131320(8, word)` (plus two direct `tk_set_flg` mirrors). The
  accumulated global at `0x30da901c` carries the other status bits
  (card, USB, power/charge-like states — bits 2–8 and up). Every writer
  of that global found in the decompilation sets/clears bits ≥ 2 only;
  bits 0 and 1 come solely from the GPIO scan. This resolves the
  apparent contradiction that one status word mixes jack, card and USB
  state: it is an OR of the scan result with an accumulated event word,
  and the jack bits have a single producer.
- Consumer: task `FUN_3016cdcc` waits the channel-8 flag object
  (`tk_wai_flg`, mode `0x11`) and passes the pattern to the status
  handler `FUN_3016bd92` under a semaphore.

There is no interrupt path for the jack, no ADC sensing, and no codec
jack-detect involvement in detection. It is a 50 ms GPIO poll.

## 3. State and rerouting: proven

### 3.1 Destination state

`FUN_3016bd92(status)` handles each status bit. For bit 0:

- Stores it to the destination short at **`0x30daa9d2`** (struct base
  `0x30daa9cc`, +6; mode word at +0, microphone-jack state at +4).
  Getter `FUN_3016d2b6()` returns it; wrapper `FUN_301313d0()` exposes
  it to the rest of the firmware. Volume code reads it on every volume
  change (§4.3).
- Depending on mode bits in the struct's mode word, calls one of three
  routing functions with the new destination:
  - mode bit 0 set → `FUN_30160f64(dest)` (lightweight switch, §4.2);
  - else mode bits `0x02|0x10|0x20` set → `FUN_30160bfc(dest)`;
  - else mode bit `0x40` set → `FUN_30160dc4(dest)`;
  - else no immediate reroute (state stored; next audio start uses it).
  The exact user-visible meaning of each mode bit was not fully traced;
  `FUN_30160aac(dest)` is a fourth routing variant called directly at
  audio start (e.g. from `FUN_3016c930` with the stored destination).
  All four implement the same destination semantics (§4.1).
- Posts a UI/system event `0x02040001 | (dest << 8)` via
  `FUN_30131a58` (flag set + acknowledgement wait). The microphone bit
  similarly posts `0x02060001 | (state << 8)`. The event consumer and
  any on-screen icon were **not traced** — open (§8). No icon claim is
  made.

Destination 1 = headphones, destination 0 = speaker. This is proven by
the register writes in §4 against the codec register map, not assumed
from the bit position.

### 3.2 What does not happen

- No volume *value* change is forced by insertion itself; the same
  user volume is applied to whichever output's volume registers are
  active (§4.3). Whether the UI keeps separate remembered volumes per
  destination was not traced — open.
- Playback is not paused/stopped on insertion in any code traced; the
  reroute happens live under the codec semaphore with DAC soft-mute
  around it in the `bfc`/`dc4` paths.

## 4. Speaker cut-off mechanism: proven

### 4.1 Codec power and mixer rerouting

All routing variants (`FUN_30160aac`, `FUN_30160bfc`, `FUN_30160dc4`)
write the same destination-dependent register sets through the codec
write wrapper `FUN_3016053a(value)`, where
`value = (reg << 9) | data` (7-bit register, 9-bit data, Wolfson
style), sent as two bytes to I2C slave **0x1B** on I2C channel 0 with
semaphore and retry/reopen. The factory checker shell confirms the
same slave address (`FUN_30012e94` dispatch, write handler
`FUN_30012946`).

Key writes, decoded against the WM8960 register map:

| Register | Dest 0 (speaker) | Dest 1 (headphones) | Meaning |
|---|---|---|---|
| R26 (0x1A) Pwr Mgmt 2 | data `0x19C` | data `0x1E0` | 0: DACL+DACR+**SPKL+SPKR**+OUT3 on, LOUT1/ROUT1 off. 1: DACL+DACR+**LOUT1+ROUT1** on, SPKL/SPKR/OUT3 off |
| R34/R35 (0x22/0x23) out mixers | `0x150` / `0x1A0` | `0x150` / `0x050` | mixer source enables differ per destination |
| R37 (0x25) right out mix | `0x1A0` | `0x150` | as above |
| R38/R39 (0x26/0x27) mono mix | `0x150` / `0x150` | `0x050` (dc4) | mono/speaker feed only for speaker |
| R36 (0x24) | `0x152` | — (not written) | speaker-path only |
| R12/R13 (0x0C/0x0D) | data `0x04E` | data `0x00F` | reserved on WM8960; variant-specific, see §5 |
| R40/R41 (0x28/0x29) SPK volume | user volume applied | — | class-D speaker volume |
| R42 (0x2A) mono volume | `0x17F` | — | speaker mono feed at full |
| R2/R3 (0x02/0x03) LOUT1/ROUT1 volume | — | user volume applied | headphone volume |

Sequence shape (aac/bfc/dc4): DAC soft-mute on
(`FUN_30160794(1)` writes R5 data `0x008`, DACMU), mixer/power writes,
a settling delay (75 ms in the speaker direction, 15 ms in the
headphone direction — `FUN_30160520` counts milliseconds), volume
applied to the newly active output, DAC soft-mute off
(`FUN_30160794(0)`: 15 ms delay, R5 data `0x000`).

So the speaker is turned off by **powering down the codec's class-D
speaker outputs (SPKL/SPKR bits in R26) and removing their mixer
feeds**, in software, in response to the GPIO-detected insertion.
No separate speaker-amplifier enable is required to explain the
behaviour, though one GPIO remains unidentified (§4.4).

### 4.2 Record-monitor path

`FUN_30160f64(dest)` is the lightweight switch used in the mode where
only monitor routing changes (record setup `FUN_30160fe0` calls
`FUN_30160f64(1)` when monitor is requested):

- dest 1: R26 = `0x1E0` (headphone outputs on, speaker off), DAC
  unmuted, GIO 111 high.
- dest 0: GIO 111 low, DAC soft-muted, R26 = `0x000` (all outputs
  off).

Inferred, strongly: **recording monitor is headphone-only by design** —
with no headphones the monitor path is shut down entirely rather than
fed to the speaker (feedback avoidance). This matches the manual's
EAR-jack monitor description. The inference is about intent; the
register writes are proven.

### 4.3 Volume routing

`FUN_301605a8(volume, dest)`:

- dest 1 writes R2/R3 (headphone LOUT1/ROUT1 volume), base data
  `0x12F` at volume 0, rising with a per-step attenuation table.
- dest 0 writes R40/R41 (speaker SPKLVOL/SPKRVOL), data `0x100`
  (update bit + zero = mute) at volume 0, base `0x17F` minus
  attenuation otherwise.

Callers pass `FUN_3016d2b6()` (the stored destination) — e.g. the
volume/mute handlers around `0x30159a7e`–`0x30159aea` and
`0x300398xx`. Volume keys therefore always drive the currently
selected output's registers. Playback initialisation
`FUN_301606ca` pre-loads both headphone volume (dest 1) and full
speaker volume registers (R40/R41 = `0x17F`, R42 = `0x000`) before
routing selects one; it does not write R26, so outputs stay off until
a routing function enables them.

### 4.4 Unidentified GPIOs in the audio path

- **GIO 111** via `FUN_30160504(x)`: `x=1` drives the pin low, `x=0`
  high. Playback init ends with it low; `FUN_30160aac` ends with it
  high for both destinations; `FUN_30160f64` sets it high for
  headphones, low for speaker; volume mute/unmute sequences pulse it.
  Candidate roles: external speaker-amp enable/mute or pop suppression.
  **Open** — the codec-internal cut-off in §4.1 is sufficient without
  it, so it is not load-bearing for the verdict, but any override patch
  must account for it (§6).
- **GIO 32** via `FUN_30160772(x)` (write + 25 ms delay), toggled at
  audio state transitions; the same pin is read as a gate in the
  microphone-jack scan (§2.1). Role open.
- **GIO 30** via `FUN_30160960(x)`: driven high at codec driver init
  (`FUN_3016097c`), low at deinit. Candidate codec reset/power. Open,
  not jack-related.

## 5. Codec identification: family proven, exact part open

Proven from the binary: I2C slave 0x1B, 7-bit-register/9-bit-data
writes, and a register map in which R0/R1 are input volumes, R2/R3
headphone volumes, R5 DAC mute, R15 reset (`0x1E00` written at
playback init), R23/R24 additional control, R25/R26 power management
with LOUT1/ROUT1/SPKL/SPKR/OUT3 bits, R34–R39 output mixers, R40/R41
speaker volumes, R42 mono volume. That is the **Wolfson WM8960 family**
map, and the routing semantics only make sense under it.

Not proven: the exact part. Two observations argue against asserting
plain WM8960:

- Firmware writes R12/R13 (reserved on WM8960) with
  destination-dependent data (`0x04E` vs `0x00F`), and R31 (also
  reserved on WM8960) with `0x0C0`/`0x000` for microphone-input
  selection (`FUN_30160fb0`: R31 data `0x0C0` for certain input modes
  when no external mic is inserted, else `0x000`). A close variant
  with extra defined registers, or harmless reserved writes, are both
  possible. The microphone-jack bit (§2.1) feeding `FUN_30160fb0`
  is proven; what R31 does on the real silicon is open.
- No chip-ID read was found in normal operation (the checker shell can
  read registers manually).

Jack-detect configuration, from the full write enumeration (§1):
R24 is written only as data `0x014` / `0x016` — **HPSWEN (bit 6) = 0**
in both, so the codec's hardware headphone switch is disabled.
R48 (HPSEL/GPIO select), R27 (OUT3CAP) and R49–R55 (class-D/PLL
control) are never written in normal operation. R23 is written
`0x043`/`0x143` (TOEN + TOCLKSEL set), which the datasheet also
requires for jack-detect debounce, but here it serves the volume
update timeout; with HPSWEN = 0 it enables no jack function.

Conclusion: even if the fitted codec could do hardware jack detect,
the firmware does not enable it. Detection and cut-off are SoC
software, as traced. This is a DM-5-only finding; the LS-100's
ADAU1761 conclusions do not transfer.

## 6. Could software override it? (analysis only)

Yes, at several levels, in increasing order of invasiveness. Nothing
here was implemented or tested.

1. **Force destination.** Patch the scan (`FUN_3002ee9c` bit 0), the
   status handler store (`FUN_3016bd92`), or the getter
   (`FUN_3016d2b6`) to return a fixed destination. Forcing dest 1
   mutes the speaker with no headphones (headphone outputs enabled
   into an empty socket; harmless electrically as far as firmware can
   tell). Forcing dest 0 keeps speaker routing with headphones
   inserted — but see the mechanical-contact caveat below, and note
   the headphone outputs would be powered down, so the headphones
   themselves would go silent.
2. **Both outputs at once.** Patch the routing functions' R26 write
   from `0x19C`/`0x1E0` to a combined value (DACL+DACR+LOUT1+ROUT1+
   SPKL+SPKR = data `0x1F8`, plus OUT3 = `0x1FC`), apply volume to
   both R2/R3 and R40/R41, and reconcile the mixer differences
   (R34–R39) and GIO 111. The codec supports simultaneous headphone +
   speaker drive under the family register map (HPSWEN = 0 row of the
   datasheet truth table: both enabled when both R26 bit pairs are
   set). Record-monitor feedback would need care: §4.2 exists
   precisely to avoid speaker monitor.
3. **Use the codec's own jack detect instead** (HPSWEN/HPSEL/TOEN):
   possible in principle if the fitted variant implements it and a
   detect pin is wired to the socket — neither is established, and it
   would be a worse design than the existing GPIO poll. Not
   recommended; listed for completeness.

Caveats that firmware alone cannot settle:

- **Mechanical socket contact.** Many recorder sockets wire the
  speaker through a normally-closed contact that opens on insertion,
  independent of any software. The firmware evidence proves software
  cut-off exists and is sufficient; it does not prove the board lacks
  a series contact. If one exists, option 1/2 cannot make the speaker
  sound with a plug fully inserted, and the GIO 4 switch and the
  speaker contact would be two functions of the same socket.
- **GIO 111's role** (§4.4) must be identified before predicting
  override behaviour; if it is a speaker-amp enable, it must be driven
  correctly in any both-outputs mode.
- Pop/click and load: enabling both output stages and changing R26
  live is exactly what the existing mute/delay sequences manage; a
  patch should reuse them.

## 7. Correction to existing DM-5 documentation

`~/workspace/dm5-updater/emulator/docs/dm5-hardware-spec.md` states
"HOLD switch on GIO 4 (active-low)", and the QEMU model
(`emulator/qemu/hw/arm/olympus_dm5.c`) comments GIO 4 as
"Direct HOLD switch on GIO 4 (1=normal, 0=HOLD)". The v1.51 binary
contradicts this: GIO 4's only reader is the jack scan
`FUN_3002ee9c`, non-inverted, and its state is the audio destination.
HOLD is presumably handled elsewhere (the POWER/HOLD slider and the
sbprc sub-processor are the obvious candidates — not traced here).
Per this investigation's read-only terms, the spec and model were not
edited; flagging for whoever next touches them. Emulator consequence:
a guest-visible GIO 4 should model the EAR jack switch, and headphone
insertion is testable in QEMU by toggling it.

## 8. Open questions and hardware tests that would settle them

Open:

1. Exact codec part/variant (R12/R13/R31 writes, §5).
2. GIO 111 and GIO 32 roles; GIO 30 confirmation.
3. Whether the socket has a mechanical speaker contact in series
   (§6) — the one thing that could limit software override.
4. UI behaviour on insertion: icon, separate per-destination volume
   memory, voice-guidance announcement. Event `0x02040001|dest<<8`
   is posted; consumer untraced.
5. Mode-bit meanings in `FUN_3016bd92` (which user states map to
   f64/bfc/dc4/no-reroute) and the GIO 32 gate mode in the mic scan.
6. v1.30 code equivalence (only strings checked; mechanism assumed
   same family, not traced).

Hardware tests, cheapest first (none performed here):

1. **Checker shell, no opening:** with the factory checker, read codec
   R24/R26/R2/R40 (`codec, read`) and sbprc GPIO banks (`sbprc, red`
   regs 3/4) while inserting/removing headphones, during playback and
   during recording. Expect R26 to flip `0x19C` ↔ `0x1E0` (data field)
   on insertion, R24 HPSWEN to stay 0, and no sbprc pin to track the
   jack. This confirms the trace end-to-end on real hardware.
2. **Partial insertion:** insert the plug part-way / use a bare plug
   that actuates the switch without making audio contact (and vice
   versa if geometry allows). If speaker cut-off follows switch
   actuation rather than audio contact, detection is the GIO 4 switch
   as traced.
3. **UI/volume observation:** note icon/announcement and whether
   volume level is remembered separately for speaker vs headphones
   across insertions.
4. **Monitor check:** start recording with monitor on, insert/remove
   headphones; expect monitor audio only via headphones, speaker
   silent throughout (§4.2).
5. **Only if opened anyway:** continuity from socket switch contact to
   SoC GIO 4, speaker wiring through any socket contact, codec
   marking, and scope/logic probe on GIO 4/32/111 during insertion.
   This settles open items 1–3 definitively.

## 9. Evidence index (v1.51)

- Jack scan: `FUN_3002ee9c` (GIO 4 → bit 0, GIO 6/GIO 32 → bit 1);
  cyclic wrapper `FUN_3002efb2`; config init `FUN_3002ec94`
  (period 50, samples 2); registration `FUN_3002e9da` →
  `FUN_30034026` → `tk_cre_cyc`, handler `0x3002efb3`.
- Status delivery: `FUN_30131320(8, word)`; accumulated word
  `0x30da901c`; consumer task `FUN_3016cdcc`; handler
  `FUN_3016bd92`; destination `0x30daa9d2`, getter `FUN_3016d2b6`,
  wrapper `FUN_301313d0`; UI event via `FUN_30131a58`.
- Codec write: `FUN_3016053a` (I2C ch 0, slave 0x1B, reg<<9|data);
  checker codec dispatch `FUN_30012e94`, write `FUN_30012946`;
  driver init `FUN_3016097c`, GIO 30 `FUN_30160960`.
- Routing: `FUN_30160aac`, `FUN_30160bfc`, `FUN_30160dc4`,
  monitor switch `FUN_30160f64`, record setup `FUN_30160fe0`,
  mic input select `FUN_30160fb0`, playback init `FUN_301606ca`,
  DAC mute `FUN_30160794` (R5), volume `FUN_301605a8`.
- GPIOs: read `FUN_3012ebac`, write `FUN_3012eac2`, GIO 111
  `FUN_30160504`, GIO 32 `FUN_30160772`.
