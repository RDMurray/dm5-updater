# Olympus DM-5 Hardware Probe & Interactive Logger Specification

**Target platform:** Olympus DM-5 (EMMA Mobile 1-D512 / ARM1176JZF-S, Dual-Boot Slot 2 C Overlay)  
**Output artifact on device:** `C:\System\dm5_hw_probe.log` (UTF-8 plain text, flushed per step, retrieved via USB MSC—no UART soldering required)  
**Goal:** Capture verified, ground-truth register snapshots, peripheral diffs, codec configurations, and storage throughput benchmarks from physical DM-5 hardware to:
1. Close remaining approximations and stubs in QEMU [`olympus_dm5.c`](../qemu/hw/arm/olympus_dm5.c) and [`dm5-hardware-spec.md`](dm5-hardware-spec.md).
2. De-risk a standalone open-source RTOS port (e.g., FreeRTOS in Dual-Boot Slot 2) with verified clock trees, pin muxing, Wolfson codec presets (including full-duplex ADC+DAC), `sbprc` power/battery/backlight behavior, LCD setup, and real eMMC/microSD multitrack throughput ceilings.

---

## 1. Design Principles & Hardware Safety Rules

1. **Strictly non-destructive:**
   - All hardware inspection uses **read-only** MMIO reads or existing stock firmware query APIs (`FUN_30131570` for `sbprc`, stock I²C/codec read helpers).
   - Audio mode transitions (playback, recording, full-duplex monitor) are driven exclusively through existing stock firmware APIs (`AudCtrlRenderStream` / `AudCtrlRenderFile`, `AudRec_Start`, `AudRec_Stop(&t, 0x80)`), never by poking raw codec/SMU/CHG registers directly.
   - Any temporary user-setting override (e.g., Rec Monitor during the headphone full-duplex step) MUST be saved before the step and restored in a `finally`/cleanup path even if the user cancels early.
2. **Allow-listed MMIO reads only (never pop hardware FIFOs):**
   - Never blindly `memcpy` entire peripheral MMIO pages. Only read explicitly allow-listed control/status/timing registers; strictly **exclude** data FIFOs and read-to-clear ports (e.g., `UART_RBR` `+0x00`, `PCM0` data FIFO, `SDHI` data buffer port `BUF0`, `SPI` RX data FIFO).
3. **Storage & `DTBase` safety:**
   - Never touch `A:` or `B:`.
   - All temporary audio/benchmark files live in `C:\System\hwprobe_tmp.*` and are unlinked immediately after each sub-test.
   - All recording tests stop with `AudRec_Stop(&t, 0x80)` so `DTBase` is never modified.
   - The log file `C:\System\dm5_hw_probe.log` is **opened with append/flush and closed after every single step**, so even an abrupt power-off or USB MSC unmount preserves every completed section.
4. **Voice Guidance first (eyes-free operation):**
   - Every phase and interactive step announces a short, clear prompt via our streaming TTS (`fmode_tts_speak_ascii`) and mirrors the prompt + key legend on the LCD (`OK: Capture`, `RIGHT: Skip`, `STOP: Save & Exit`).
   - All large capture buffers (`.bss` scratch, diff tables, benchmark buffers) live in the overlay's static `.bss` (`0x33600000+`), never on `USRAPP`'s 4 KiB stack.

---

## 2. Entry Points & User Controls

### Invocation
- **UI (Physical DM-5):** Folder Mode Context Menu (`F3`) → **`HW Probe`** (or a dedicated debug menu entry when compiled with `-DDM5_ENABLE_HW_PROBE=1`), with a 1-step confirmation (`OK` to start, `STOP` to cancel).
- **UART0 Debug Shell (QEMU / Automated Testing):** `fmode probe auto` (runs Phase A non-interactively) and `fmode probe step <name>` (runs a single named capture).

### Interactive Controls (Phase B)
| Key | Action |
|---|---|
| `OK` | Capture current step snapshot + diff vs. baseline, speak confirmation, advance |
| `RIGHT` | Skip current step (logs `[STEP <name> skipped=1]`) and advance |
| `LEFT` | Repeat spoken prompt for the current step |
| `STOP` | Flush & close log, restore any temporary state, announce summary, exit to Folder Mode |

*(Special case: **HOLD switch** and **USB attach** steps use automatic state-change polling because normal keypad keys are blocked during HOLD or USB MSC.)*

---

## 3. Capture Plan: Two Phases

### Phase A — Fully Automated Capture (No User Intervention, ~15–20 s)

Spoken intro: *"Starting automatic hardware probe. Please wait."*

| # | Step ID | What It Drives / Captures | Why It Matters |
|---|---|---|---|
| A1 | `cpu_vfp_mmu` | ARM1176 CP15 (`MIDR`, `CTR`, `SCTLR`, `TTBR0`, `DACR`, `CPACR`), VFPv2 (`FPEXC`, `FPSID`, `MVFR0`, `MVFR1` if CPACR allows), `AINT` enabled IRQ masks (`0xC0020000` `IEN0..2`), and active `SYSCNT` status (`0x30daa9cc`). | Confirms cache geometry, VFPv2 availability/context state under eT-Kernel, and exact hardware IRQ set. |
| A2 | `clocks_pinmux_gpio` | Allow-listed `SMU` (`0xC0110000–0xC0110900` PLLs, dividers, clock gates), all `CHG_PINSEL` & `CHG_PULL` (`0xC0140200–0xC0140390`), and `GIO` banks 0–3 (`0xC0050000` direction/output/input). | Gives exact CPU/bus/audio clock frequencies and complete 128-pin board muxing. |
| A3 | `display_regs` | `LCDC` (`0x40270000`) timing/format registers, `IMC` (`0x40260000`) layer/stride/alpha registers, and (via a lightweight hook on `FUN_301a68b0` / `FUN_301a6f1c`) optional LCD panel command log. | Required to bring up the real QVGA panel cleanly in FreeRTOS (QEMU only reads IMC framebuffer base). |
| A4 | `baseline_idle` | Full baseline snapshot of: `sbprc` registers (`0x00..0x7F` via `FUN_30131570`), Wolfson codec I²C chip ID + full register table, `PCM0` (`0x400D0000`), `DMAC` ch `0x0C`/`0x19` (`0x40090000`), `GIO` inputs, and `0x30daa9cc`. | Reference baseline against which every subsequent step computes an automatic `[DIFF]` block. |
| A5 | `audio_spk_play_44k` | Opens `AudCtrlRenderStream` (44.1 kHz stereo, speaker output, low-level/silent PCM) → while actively streaming, snapshots Wolfson codec regs, `PCM0`, `DMAC` ch `0x0C`, `SMU` audio clocks, and `GIO` (speaker amp enable) → closes cleanly. | Captures exact speaker DAC path, amp GPIO, and 44.1 kHz I²S/DMA config. |
| A6 | `audio_spk_play_48k` | Switches codec clock via `AudCtrlSetCodecClock(0, 48000)` (or plays a tiny generated 48 kHz temp WAV via `AudCtrlRenderFile`) → snapshots Wolfson PLL/clock regs, `SMU` audio dividers, and `PCM0` → restores 44.1 kHz. | Reveals how EM1-D512 + Wolfson switch between 44.1 kHz and 48 kHz clock families. |
| A7 | `audio_rec_44k` | Calls `AudRec_Start` to `C:\System\hwprobe_tmp.wav` (44.1 kHz 16-bit stereo WAV, internal mics, Rec Monitor OFF) → after 500 ms snapshots Wolfson codec regs, `PCM0`, `DMAC` ch `0x19`, `SMU`, and `GIO` → `AudRec_Stop(&t, 0x80)` + `fat_unlink_w`. | Captures internal stereo mic bias, preamp gains, ADC path, and RX DMA config. |
| A8 | `audio_rec_96k` | Same as A7 at 96 kHz 16-bit stereo WAV (`mode_id = 0x0035`) → snapshots Wolfson + `SMU` + `PCM0` → stops and deletes temp file. | Verifies high-rate clock multipliers and PCM0/codec oversampling settings. |
| A9 | `storage_bench_c` | Snapshots live `SDHI1` (`0x50090000` eMMC) control/clock/bus-width regs; runs timing benchmark on `C:\System\hwprobe_bench*.bin` (then deletes): (1) 2 MiB sequential write & read in 64 KiB blocks, (2) **4-track & 8-track interleaved read** (64 KiB chunks) + 1-track write, logging average MB/s and worst-case single-call latency in ms via `tk_get_otm`. | Quantifies real-world eMMC throughput and worst-case FAT32 stall latency for multitrack DAW ring-buffer sizing. |
| A10 | `backlight_dim` | *(Optional / fast)* Records `sbprc` backlight registers at bright state (`*(0x30daa9cc+8) == 1`) and, if backlight dim timeout is short or triggered via stock helper, logs dimmed (`2`) vs bright (`1`) diff. | Maps `sbprc` backlight PWM registers accurately in QEMU and FreeRTOS. |

---

### Phase B — Speech-Guided Interactive Hardware Steps (User-Paced, All Skippable)

Spoken transition: *"Automatic tests complete. Interactive hardware steps. Press OK to capture, Right to skip, Left to repeat, or Stop to finish."*

| # | Step ID | Spoken Prompt | Capture Logic & Notes |
|---|---|---|---|
| B1 | `hp_plugged_and_fullduplex` | *"Plug in headphones, then press OK, or press Right to skip."* | 1. Snapshots `GIO`, `sbprc`, `fw_get_headphone_flag()` vs. `baseline_idle` (verifies `GIO 4` headphone detect).<br>2. **Auto-runs Headphone Playback** (`AudCtrlRenderStream`, 500 ms silent PCM) → snapshots Wolfson headphone amp regs & `GIO`.<br>3. **Auto-runs Full-Duplex Recording + Rec Monitor** (`AudRec_Start` with Rec Monitor temporarily enabled—safe from acoustic feedback because headphones are connected!) → snapshots Wolfson codec, `PCM0`, and **both** `DMAC` ch `0x0C` (TX) & ch `0x19` (RX) active simultaneously, then restores Rec Monitor setting and deletes temp file! |
| B2 | `hp_unplugged` | *"Unplug headphones, then press OK."* | Confirms headphone-detect pin & Wolfson output switch revert cleanly to speaker baseline. (Skipped automatically if B1 was skipped.) |
| B3 | `ext_mic_plugged` | *"Plug in an external microphone, then press OK, or press Right to skip."* | Snapshots `GIO` (`GIO 6` / `GIO 32`) + `sbprc`; briefly runs `AudRec_Start` (500 ms) to capture external-mic bias & input muxing in Wolfson codec, then prompts *"Unplug external microphone, then press OK."* |
| B4 | `sd_card_state` | *"Insert a microSD card, then press OK, or press Right to skip."* *(Or if already inserted at start: prompts to remove & reinsert if user wants the absent/present diff.)* | Snapshots `sbprc` card-detect bit (`reg 4 bit 0`), `0x30daa994` mount mask, and `SDHI0` (`0x50050000`) control/clock/bus-width regs. If `D:` is mounted, runs a compact `storage_bench_d` (1 MiB seq + 4-track interleaved read, cleaned up immediately). |
| B5 | `hold_switch_auto` | *"Slide the Hold switch on, wait one second, then slide it back off. Or press Right to skip."* | **Auto-polled (no `OK` needed while HOLD is on):** polls `*(short *)(0x30daa9cc + 0x26)` and `sbprc` every 50 ms (15 s timeout, `RIGHT` skips). The instant HOLD transitions `0 → 1`, captures `sbprc` + `GIO` diff in RAM; once HOLD returns `1 → 0`, flushes log, plays a confirmation beep, and advances automatically! |
| B6 | `usb_and_charger` | *"Plug in a USB charger or PC cable, wait two seconds, then unplug it. Or press Right to skip."* | **MSC-safe RAM-buffered capture:** Plugging into a PC may trigger stock USB MSC (which unmounts `C:` while connected). The probe therefore polls `sbprc` reg `1` (`VBUS_DET` / `DCIN_DET`) and `USB UDC` (`0xCC010000`) every 100 ms: the moment `VBUS` or `DCIN` goes high, it captures `sbprc` (`0x00..0x7F`, including battery ADC `0x55` and charge control `0x43`), `GIO`, and allow-listed `0xCC010000` USB UDC/PHY regs into **static `.bss` RAM**. As soon as `C:` is mounted again (immediately for a wall charger, or on USB detach for a PC), it flushes the buffered snapshot to `C:\System\dm5_hw_probe.log`! |
| B7 | `complete` | *"Hardware probe complete. Log saved to System folder. Press OK to return."* | Writes `[END]` footer with total elapsed time and step summary (`captured` / `skipped` counts), closes file, and returns to Folder Mode. |

---

## 4. Log File Format (`C:\System\dm5_hw_probe.log`)

Designed to be both human-readable and trivially parsed by a future `emulator/tools/parse_hw_probe.py`:

```ini
# DM5_HW_PROBE version=1 fw=110920-FM model=0x0240 region=2
[STEP cpu_vfp_mmu t_ms=12400]
CP15 MIDR=0x410FB767 CTR=0x1D192992 SCTLR=0x0005107D TTBR0=0x31B00000 DACR=0x00001555 CPACR=0x00F00000
VFP FPSID=0x410120B5 FPEXC=0x40000000 MVFR0=0x11111111 MVFR1=0x00000000
AINT IEN0=0x... IEN1=0x... IEN2=0x...

[STEP baseline_idle t_ms=12610]
SYSCNT status=0x00000000 bl_state=1 hold=0 hp=0 sd=1 vol_mask=0x3
SMU 0xC0110000=0x... 0xC0110080=0x... ...
CHG_PINSEL 0xC0140200=0x... ...
GIO0 E1=0x... OL=0x... I=0x...
SBPRC 0x00: 00 05 ... (16 bytes per line, 0x00..0x7F)
CODEC_I2C bus=0 addr=0x1A: 0x00=0x0000 0x01=0x0000 ...
PCM0 0x400D0004=0x... 0x400D0008=0x... ...
DMAC_0C ...
DMAC_19 ...

[STEP hp_plugged_fullduplex t_ms=48200]
# Full snapshot omitted for unchanged blocks; exact diffs logged automatically:
DIFF GIO0_I: 0x00000010 -> 0x00000000 (xor=0x00000010)
DIFF CODEC 0x02: 0x0000 -> 0x0179
DIFF CODEC 0x34: 0x0000 -> 0x0140
DIFF PCM0 0x400D0008: 0x... -> 0x...
DIFF DMAC_0C ...
DIFF DMAC_19 ...

[STEP storage_bench_c t_ms=21500]
BENCH C: seq_write_2m_ms=420 (4.88 MB/s) seq_read_2m_ms=190 (10.78 MB/s)
BENCH C: mix_4trk_read_ms=... max_stall_ms=...
BENCH C: mix_8trk_read_1trk_write_ms=... max_stall_ms=...

[END t_ms=95100 captured=15 skipped=1]
```

**Why automatic `[DIFF]` blocks matter:**
Comparing 128 bytes of `sbprc`, 60+ Wolfson codec registers, and 4 GPIO banks by eye across 15 steps is error-prone. Keeping `baseline_idle` in `.bss` (~2 KiB) and emitting explicit `DIFF <block> <reg>: <old> -> <new>` lines right inside every step makes every hardware state change immediately legible.

---

## 5. Pre-Implementation RE Checklist (Quick Ghidra Verification)

Before writing `firmware_mod/src/hw_probe.c`, verify these 5 small details in `DM5v151.gpr` (~15 minutes):

1. **Wolfson Codec Read API & I²C Bus/Address:**
   - Locate the function behind the built-in `codec` UART shell command (`CODEC READ send_addr` at string offset `0x14263`) and `FUN_3016053a` / `FUN_301605a8` so we know:
     - Which I²C controller (`I2C0` vs `I2C1`), 7-bit slave address, and register width (7-bit reg + 9-bit data vs 8-bit/16-bit) the Wolfson codec uses.
     - Whether the stock firmware maintains a **software register shadow cache** in RAM (many Wolfson codecs are write-only on I²C or have limited readback—if stock firmware keeps a shadow array, dumping *both* the shadow array and live I²C readback guarantees 100% accuracy!).
2. **`sbprc` Safe Read Range (`FUN_30131570`):**
   - Verify whether any `sbprc` register in `0x00..0x7F` has read side-effects (we already verified `FUN_3017df64` clears interrupt status regs `5..8` explicitly via writes `FUN_301314e8(5..8, bits)`, not reads; confirm no other reg is clear-on-read or causes SPI timeouts).
3. **Rec Monitor Setting Getter/Setter:**
   - Identify the getter/setter for Preferences → **Rec Monitor** (likely alongside `FUN_301595f0`..`FUN_3015979c`) so Step B1 can cleanly toggle Rec Monitor ON during headphone recording and restore the user's original setting afterward.
4. **Safe MMIO Offset Allow-Lists:**
   - Cross-check Renesas `R19UH0030EJ0800` + Ghidra drivers to confirm read-safe register offset lists (skipping data FIFOs) for `PCM0` (`0x400D0000`), `DMAC` (`0x40090000`), `SDHI0`/`SDHI1` (`0x50050000`/`0x50090000`), `LCDC` (`0x40270000`), `IMC` (`0x40260000`), and `USB UDC` (`0xCC010000`).
5. **CPACR / VFPv2 Read Guard:**
   - Confirm whether `FPEXC`/`FPSID` reads trap with Undefined Instruction if `CPACR` bits `23:20` (CP10/CP11) are `0` in stock eT-Kernel; read `CPACR` first and only read `FPSID`/`MVFR0`/`MVFR1` when CP10/CP11 access is enabled (or temporarily enable CP10/CP11 in privileged mode and restore it).

---

## 6. Verification & Downstream Use

1. **QEMU Dry-Run First:**
   - Run `fmode probe auto` and drive Phase B via `dm5ctl.py` (`key`, `switch hold`, `sd` image) in QEMU `olympus-dm5` before flashing to hardware—verifying zero hangs, zero stack overflow, clean TTS prompts, and valid log formatting.
2. **Physical Hardware Run:**
   - Flash Slot-2 build, trigger `HW Probe`, follow spoken prompts (~2 minutes total), connect USB, copy `C:\System\dm5_hw_probe.log` to the repo/workspace.
3. **Feeding Results Back Into the Project:**
   - Update [`dm5-hardware-spec.md`](dm5-hardware-spec.md) with verified CPU/audio clocks, Wolfson model & register presets, `sbprc` map, pin-mux table, and eMMC/SD throughput numbers.
   - Tighten QEMU [`olympus_dm5.c`](../qemu/hw/arm/olympus_dm5.c) (`sbprc`, Wolfson I²C responses, `SMU`, `GIO 4` headphone vs `sbprc` HOLD) so FreeRTOS bring-up in QEMU matches physical silicon closely.
   - Export verified hardware constants directly into a clean board header (`dm5_board.h`) for the FreeRTOS Slot-2 port.
