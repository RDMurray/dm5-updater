# Olympus DM-5 (EMMA Mobile 1-D512) Hardware, OS & Storage Specification

Recovered via Ghidra 12.2 headless analysis of unmodified Olympus DM-5 v1.51 firmware (`res251.bin`, SHA-256 `d61c30b2bd1973f9ae43f72286cad16d26bb79fbfaa09bf3d64e9306ebcd640b`) and live execution under QEMU `olympus-dm5`, cross-referenced with Renesas EMMA Mobile 1-D512 (`R19UH0030EJ0800`) and TRON Forum `tef_em1d` (`tkernel_2`).

---

## 1. SoC, CPU & Operating System

- **Product Family:** Olympus **T2020** platform (shared unmodified firmware binary across DM-3 / DM-4 / DM-5; model identity & region come from `B:/system/T2020_def_prm.dat`).
- **SoC:** NEC / Renesas **EMMA Mobile 1-D512** (`EM1-D512`, MC-10118B)
- **CPU Core:** **ARM1176JZF-S** (ARMv6KZ, little-endian, mixed ARM + Thumb-1, VFPv2, CP15 MMU with `TTBR0`/`TTBR1`, `CONTEXTIDR` ASID, `TPIDRPRW`, high exception vectors at `0xFFFF0000`)
- **Co-processor:** **SPXK701** audio DSP (OMF / OpenMAX IL Media Engine: `OMX.NEC.EL.SRC`, `OMX.NEC.EL.DVM`, EQ/NS/codecs)
- **RTOS:** eSOL **eT-Kernel** (T-Kernel 2.0 / μITRON, `eBinder/projects/em1p`)
  - **System tick:** 1 ms periodic timer on `TI0` (AINT IRQ 54).
  - **Idle power management (`FUN_302e98bc`):** drops SMU power mode (`0xC0110080 = 4`), enters MEMC self-refresh (`0x80010730 = 1`), executes ARM1176 `WFI` (`MCR p15, 0, Rd, c7, c0, 4`), then restores SMU power mode on interrupt wakeup.
  - **Core RTOS tasks:** `USRAPP` (UI / GEAL), `KEYCNT` (keypad scanner), `TTSCNT` (`FUN_3015c5f6`, Nuance Vocalizer Mobile v5 voice guidance), `DTBase` (media/folder index database), and `SHELL` (interactive debug shell on UART0).
  - **Built-in UART0 debug shell:** prints `*** Olympus Imaging build 110920-01 ***` on boot and accepts interactive commands (`help`, `tsk`, `flg`, `mbx`, `dtbconinf`, `add_filesys` → `fsremain`/`fssrch`/`fscnt`, etc.).

---

## 2. Memory Map (Static L1/L2 Page Tables at `0x30DEC000` / `0x30DF0000`)

| Physical / Virtual Address | Size | Attributes (L1/L2) | Purpose |
|---|---:|---|---|
| `0x00000000–0x01FFFFFF` | 32 MB | Cached (`C=1,B=1`) | External CS0 / Flash window |
| `0x20000000–0x200FFFFF` | 1 MB | Device | External Bus CS2 (AB0) |
| `0x2FFF0000–0x2FFFFFFF` | 64 KB | Boot-only (unmapped after MMU) | AB0 External Bus Address Windows (`boot_configure_address_windows`) |
| `0x30000000–0x337FFFFF` | 56 MB | Cached (`TEX=4,B=1`) | Mobile DDR SDRAM: firmware code/RODATA, BSS (`0x30DF040C..0x317E4398`), L1 table (`0x31B00000`), L2 table (`0x31B04000`), heap |
| `0x33800000–0x33FFFFFF` | 8 MB | Uncached (`TEX=1`) | Mobile DDR SDRAM: DMA rings, LCD RGB565 framebuffers, DSP OMF shared buffers |
| `0x40000000–0x402FFFFF` | 3 MB | Device | High-speed peripherals: M2M (`0x40080000`), 30-ch DMAC (`0x40090000`), SIZ/ROT (`0x400A0000`, `0x40250000`), PCM0 (`0x400D0000`), SPI2 (`0x40130000`), IMC (`0x40260000`), LCDC (`0x40270000`) |
| `0x50000000–0x500FFFFF` | 1 MB | Device | `8250_em` UART0 (`0x50000000`), UART1 (`0x50010000`), UART2 (`0x50020000`), I2C1 (`0x50030000`), I2C0 (`0x50040000`), SDHI0 microSD (`0x50050000`), SDHI1 eMMC (`0x50090000`) |
| `0x60000000–0x600FFFFF` | 1 MB | Device | SPXK701 DSP SRAM & control/status registers (`0x60000100`, `0x60000140`, `0x60000180`, `0x600001B4`) |
| `0x80000000–0x8FFFFFFF` | 256 MB | Device (`TEX=2`) | MEMC controller (`0x80000000`, self-refresh status at `0x80010730`) & uncached external alias |
| `0xA0000000–0xA001FFFF` | 128 KB | Cached | Internal SRAM (first 4 KB of `res251.bin` boot stub at `0xA0000000..0xA0000FFF`, initial SP `0xA001FFF0`) |
| `0xC0000000–0xC01FFFFF` | 2 MB | Device | APB peripherals: TI0–TI3 (`0xC0000000`), AINT & DSP IPC (`0xC0020000`, `0xC002C030`), GIO (`0xC0050000`), boot storage/clk (`0xC00A1000`/`0xC00A2000`), PWM/backlight (`0xC0101000`), SMU (`0xC0110000`), SPI0 `sbprc` (`0xC0120000`), SPI1 (`0xC0130000`), CHG (`0xC0140000`) |
| `0xCC000000–0xCC0FFFFF` | 1 MB | Device | USB 2.0 UDC (`0xCC010000`) |
| `0xFFFF0000–0xFFFF0FFF` | 4 KB | L2 (`PA 0x30000000`) | ARM High Vectors (mirrors SDRAM `0x30000000`) |

---

## 3. Boot Sequence

The unmodified firmware binary (`t2020_firm.bin` / `res251.bin`, `14,619,660` bytes) is split into a 4 KB SRAM stage-1 stub (`[0x0000..0x0FFF]`) and the main SDRAM image (`[0x1000..]`).

1. **SRAM Boot Stub (`0xA0000000`, optional `boot=sram` mode):**
   - `boot_init_clock_pll` (`0xA00001E4`): configures SMU PLLs (`0xC0110080..0x98`), polling `(SMU+0x80 & 0xF00) == (mode << 8)` and `(SMU+0x98 & 0xF) == 0`.
   - `boot_configure_bus_controller` (`0xA00005F0`): configures CHG (`0xC0140200..0x38C`).
   - `boot_init_storage_controller` (`0xA0000AD4`): initializes `0xC00A2020` (bit 1 ready) and polls `0xC00A2010` / `0xC00A1010` (`0x300` ready).
   - `boot_configure_address_windows` (`0xA00008FC`): sets AB0 bus windows (`0x2FFF0000`).
   - `boot_reset_cp15` (`0xA0000078`): invalidates cache/TLB, sets `DACR = 5`, `SCTLR = 0x1000`.
   - `boot_load_sdram_image` (`0xA0000D08`): reads `0xDF040C` bytes from eMMC (`SDHI1` at `0x50090000`, LBA 1) into SDRAM `0x30000000` and jumps to `0x30000000`.
2. **SDRAM Startup (`0x30000000` → `0x300000E0`, default QEMU fast-boot entry):**
   - Zeroes BSS (`0x30DF040C`, size `0x9F3F8C`).
   - Copies L1 page table `0x30DEC000` → `0x31B00000` (16 KB) and L2 page table `0x30DF0000` → `0x31B04000` (1 KB).
   - Enables ARMv6 MMU (`TTBR0 = 0x31B00000`, `DACR = 0x00001555`) and enters eT-Kernel initialization (`0x30084F40` → `0x30085108`).
3. **Filesystem, DSP & UI Bring-up:**
   - Mounts internal eMMC (`SDHI1`, `disk_mount` → `FUN_30027fbc` → `FUN_301f93a2`) as `A:`, `B:`, `C:`.
   - Loads `B:/system/T2020_def_prm.dat` (`FUN_301593c4`), boots the SPXK701 DSP via `SMU+0x0000 = 0` + 3-phase IPC handshake (`0x00FF4000`), initializes `DTBase` on `C:`, plays `B:/system/alarm/AlarmOpening.wav`, starts GEAL UI, and speaks the initial Clock Setup / Voice Guidance prompts via Nuance TTS.

### Dual-Boot Stage-1 Architecture (Hardware Verified)

Built by [`emulator/tools/build_dualboot_image.py`](../tools/build_dualboot_image.py) and **verified on physical DM-5 hardware** (flashed via `DM5Updater.exe`) as well as QEMU `boot=sram`:

- **Hook & code placement:** Replaces the single instruction at `0xA0000D64` (`cmp r12, #0` in `boot_load_sdram_image`, immediately after eMMC High-Speed `CMD6` switch) with `b 0xA0000DAC`. The 456-byte ARMv6 stub occupies `0xA0000DAC–0xA0000F73` inside the 596-byte zero tail (`0x0DAC–0x0FFF`, leaving 140 bytes spare).
- **Stage-1 pin muxing requirement:** `boot_configure_bus_controller` leaves keypad pins muxed to alternate functions with pull-ups disabled (`CHG_PINSEL_G000=0x55408014`, `CHG_PINSEL_G080=0x5555557F`, `CHG_PULL0=0x11051155`); the OS normally configures GPIO + pull-ups later (`FUN_3012e81a`/`FUN_3012e8a8`). The Stage-1 stub explicitly saves `CHG_PINSEL` and `CHG_PULL` for the trigger row/col pins, temporarily switches them to GPIO with input pull-up on the column pin, runs a 2-phase active-low verification (drive row HIGH → confirm column reads HIGH; drive row LOW → confirm column reads LOW) to reject floating lines, and restores `CHG_PINSEL`/`CHG_PULL` before returning.
- **Trigger key:** Default `F1` (left soft key, `GIO 85` row / `GIO 7` col, matrix bit 9). Note that `POWER`/`HOLD` is a single 3-position slider on the DM-5, so `HOLD` cannot be used as a power-on trigger.
- **Partition 1 slot layout (max `137,086` sectors / `70,188,032` bytes before `B:` at `LBA 137,088`):**
  - `0x00000000–0x00000FFF` (`LBA 1..8`): Patched 4 KiB Stage-1 SRAM stub.
  - `0x00001000–0x00DF140B` (`LBA 9..28,554`): Slot 1 — unmodified stock DM-5 v1.51 SDRAM image.
  - `0x01000000–0x010001FF` (`LBA 32,769` / `0x8001`): Slot 2 512-byte `DM5B` header (`magic = 0x42354D44`, `flags`, `payload_size`, `load_addr`, `entry_addr`, `checksum32` = sum of little-endian 32-bit words).
  - `0x01000200+` (`LBA 32,770+`): Slot 2 raw SDRAM payload (up to 48 MiB).
- **Fail-safe fallback:** If `F1` is not held, or if the `DM5B` magic, alignment/bounds (`payload_size` 4-byte aligned, `<= 48 MiB`, `load_addr`/`entry_addr` in `0x30000000..0x33FFFFFF`), or 32-bit word checksum fails, the stub restores `r3`, `r12`, `CHG`, and `GIO` registers and branches to `0xA0000D68` to execute the unmodified stock Slot-1 load path.

---

## 4. Storage Layout & Factory Configuration

### Internal eMMC (`SDHI1` at `0x50090000`, IRQ 29)
The firmware's factory MBR template at VA `0x30DAC220` (`f_mkfs` at `0x301B7740`) defines **three primary partitions**, where Partition 1 (`A:`, `boot=0x80`, `type=0x06`, starting at **LBA 1**, `137,086` sectors / `66.94 MiB`) is **not formatted** and holds the raw `t2020_firm.bin` boot image directly; Partition 2 (`B:`, `LBA 137,088`, FAT16) holds `B:/system/`; and Partition 3 (`C:`, `LBA 677,376`, FAT32) holds user storage. The MBR scanner (`FUN_30027fbc` / `FUN_301f93a2`) registers entries sequentially by MBR type byte, so Partition 1 consumes `A:`, pushing system assets to `B:` and user storage to `C:`. [`emulator/tools/build_emmc_image.py`](../tools/build_emmc_image.py) replicates the 3-partition `A:`/`B:`/`C:` layout with raw `t2020_firm.bin` at LBA 1 (`build/emmc_v151.img`, 288 MiB default, auto-expanding for large dual-boot images):

| Region / Partition | Drive | Start LBA | Size | Contents |
|---|---|---:|---:|---|
| MBR | — | `0` | 512 B | 3 primary FAT32 LBA (`0x0C`) partition entries |
| Raw firmware area | — | `1` (`0x200`) | ~14 MB (32 MiB reserved) | Verbatim `t2020_firm.bin` (`res251.bin`) for SRAM bootloader |
| Partition 1 | **`A:`** | `65536` (32 MiB) | 32 MiB | Hidden boot/factory partition (`DM5_BOOT`) |
| Partition 2 | **`B:`** | `131072` (64 MiB) | 96 MiB | Hidden system partition (`DM5_SYS`): `B:/system/` containing all 284 `st2` assets (`omf/`, `alarm/`, `nuance/` TTS & ASR voices, `OL_GUIDE/*/guide.xml`, fonts) and `B:/system/T2020_def_prm.dat` |
| Partition 3 | **`C:`** | `327680` (160 MiB) | 128 MiB | Internal user storage (`OLYMPUS_DM5`): `RECORDER/FOLDER_A`..`FOLDER_E`, `MUSIC`, `PODCAST`, `AUDIBLE`, `DAISY`, `PICTURE`, `TEXT`, `SCHEDULE`, `System/Update`, plus firmware-created `DTBase` indices and settings backup |

- **External microSD (`SDHI0` at `0x50050000`, IRQ 5):** mounted as **`D:`** when inserted. Card-detect is active-low on `sbprc` (SPI0 `0xC0120000`) register `4` bit `0` (`0` = card in, `1` = no card).
- **FAT32 8.3 short-name rule:** the firmware opens uppercase 8.3 paths such as `B:/SYSTEM/OL_GUIDE/EN/guide.xml`; lowercase 8.3 filenames must receive plain uppercase 8.3 short names (`SYSTEM`, `GUIDE.XML`) without `~1` tilde mangling.

### Factory Parameters (`B:/system/T2020_def_prm.dat`)
`0xDA8`-byte `OIDO` parameter block (no checksum; firmware's compiled fallback template at VA `0x3043E270` defaults to Region `0` / JP and Model `"DM-4    "`):

| Offset | Type | Meaning |
|---|---|---|
| `0x024` (`0x0C + 0x18`) | `uint16` | Factory region (`FUN_3015883a`): `0` = Japan (JP *Kyoko*), `2` = Americas/US (US English *Jill*, 3 languages), `3` = Europe/UK (UK English *Serena*, 11 languages) |
| `0x034` (`0x0C + 0x28`) | `char[8]` | Space-padded model ID (`FUN_30158840`): `"DM-5    "` (used in System Info, `C:` volume label, and recording tags) |
| `0x03C` (`0x0C + 0x30`) | `char[9]` | Serial number (`FUN_30158846`), default `"000000000"` |
| `0x8A6` (`0x87C + 0x2A`) | `uint8` | Default UI/Voice Guidance language (`0` = Japanese, `1` = English) |

---

## 5. Interrupt Controller & Verified Peripheral Map

### AINT (`0xC0020000`, 96 IRQs)
- T-Kernel mapping (`FUN_3021b4f8`): `dintno = AINT_IRQ + 0x20` (`AINT_IRQ` in `0..95`).
- Registers: `IT0_IEN0/1/2` (`+0x000/+0x004/+0x100`), `IT0_IDS0/1/2` (`+0x008/+0x00C/+0x104`), `IT0_RAW0/1/2` (`+0x010/+0x014/+0x108`), `IT0_MST0/1/2` (`+0x018/+0x01C/+0x10C`, polled by `irq_vector_dispatch` at `0x30000044`), `IT0_IIR0/1/2` (`+0x020/+0x024/+0x110`).

| AINT IRQ | `dintno` | Peripheral / Driver | Base Address |
|---:|---|---|---|
| 3 | `0x23` | SPXK701 DSP OMF IPC (`idsp`, `FUN_301c55e2`) | `0xC002C030`, `0xC002003C`, `0xC002005C` |
| 5 | `0x25` | SDHI0 (external microSD) | `0x50050000` |
| 8 | `0x28` | UART0 (`8250_em`, debug shell) | `0x50000000` |
| 14 | `0x2E` | PCM0 audio interface (`FUN_301c2b64`) | `0x400D0000` |
| 20 | `0x34` | LCDC VSync (`FUN_301827b6`, 60 Hz) | `0x40270000` |
| 22, 23, 72 | `0x36`, `0x37`, `0x68` | M2M / SIZ / ROT graphics engines | `0x40080000`, `0x400A0000`, `0x40250000` |
| 29 | `0x3D` | SDHI1 (internal eMMC) | `0x50090000` |
| 33, 39 | `0x41`, `0x47` | I2C0 / I2C1 | `0x50040000`, `0x50030000` |
| 37 | `0x45` | 30-channel DMAC (`FUN_30218798`, `FUN_30218514`) | `0x40090000` |
| 50 | `0x52` | GIO / Sub-processor (`FUN_3000251a`, `FUN_30133f72`) | `0xC0050000` |
| 54 | `0x56` | TI0 1 ms RTOS tick timer | `0xC0000000` |
| 70 | `0x66` | IMC display companion (`FUN_301bf862`) | `0x40260000` |

### UART0–2 (`0x50000000`, `0x50010000`, `0x50020000`)
- EMMA Mobile `8250_em` with 32-bit register stride: `THR/RBR = +0x00`, `IER = +0x04`, `IIR = +0x08`, `FCR = +0x0C`, `LCR = +0x10`, `MCR = +0x14`, `LSR = +0x18` (`0x60` = `THRE|TEMT`, `0x01` = `DR`).

### LCDC (`0x40270000`) & IMC (`0x40260000`)
- 240×320 QVGA (`H_ACTIVE=240`, `V_ACTIVE=320`, 60 Hz VSync IRQ 20).
- Verified `LCDC` timing registers from `FUN_301827b6`: `0x40270030` `H_TOTAL=258 (0x102)`, `0x40270034` `H_ACTIVE=240 (0xF0)`, `0x40270038` `H_SYNC=6`, `0x4027003C` `H_PORCH=12`, `0x40270040` `V_TOTAL=338 (0x152)`, `0x40270044` `V_ACTIVE=320 (0x140)`, `0x40270048` `V_SYNC=6`, `0x4027004C` `V_PORCH=12`.
- IMC Layer 0–3 framebuffer base registers at `0x40260234`, `0x40260334`, `0x40260434`, `0x40260534` point to 16-bit RGB565 framebuffers in uncached SDRAM (`0x33800000..0x33FFFFFF`).

### Phase 0 Note: `0xCC010000` Window & USB UDC
- In both DM-5 (`0x30091220`) and LS-100 (`0x30003ba4`), `0xCC010000` is mapped as Device (`0xCC000416` in L1 tables); the stock kernel writes `-1` to `0xCC01E200..0xCC01E214` (secondary interrupt-bank clear) alongside `AINT` (`0xC0020000`). The standalone ThreadX OS and QEMU `em1d_udc` model place the configurable `nbu2ss` USB 2.0 UDC register block at `0xCC010000..0xCC0101FF` (`EM1D_USB_UDC_BASE`, IRQ 16 `EM1D_IRQ_USB_UDC`), leaving `0xCC01E200` untouched. On physical hardware bring-up, confirm the exact silicon `nbu2ss` MMIO base/IRQ and `SBPRC` `VBUS_DET` status register before flashing over the USB cable.

### GIO (`0xC0050000`) Keypad Matrix, Switches & LEDs
- 4 banks × 32 pins (`+0x00`, `+0x40`, `+0x80`, `+0x200`; `GIO_E1=+0x00`, `GIO_E0=+0x04`, `GIO_OL=+0x08`, `GIO_OH=+0x0C`, `GIO_I=+0x10`).
- **4×3 keypad matrix (`FUN_3002ee22`, `FUN_3002ed1c`, `FUN_301a9ea2`):**
  - Scanned every **50 ms** with **2-sample debounce** (requires ≥ 100 ms continuous press; `olympus_dm5.c` latches brief taps to a 115 ms minimum pulse).
  - Rows driven active-low: `GIO 86, 108, 109, 85`; Columns read active-low: `GIO 7, 3, 2`.
  - Logical bits (`row * 3 + col`, verified from `FUN_301a9ea2`, `FUN_30207ecc`, `FUN_3004f8ee`): `0=unused`, `1=VOICE` (side button), `2=F3` (right soft key), `3=UP/VOL_UP`, `4=DOWN/VOL_DOWN`, `5=RIGHT`, `6=LEFT`, `7=STOP`, `8=OK/PLAY/SELECT`, `9=F1` (left soft key), `10=F2` (middle soft key), `11=REC`.
- **Direct I/O:** EAR (headphone) jack switch on `GIO 4` (high = inserted; polled every 50 ms by `FUN_3002ee9c` in v1.51, asymmetric 2-sample debounce — correction 2026-12-29, see `docs/re/REPORT-DM5-HP.md`; earlier revisions wrongly called GIO 4 the HOLD switch), external-mic jack on `GIO 6` (low = inserted, same scan), `REC` LED on `GIO 14`, `PLAY` LED on `GIO 15`, backlight PWM at `0xC0101000`. Headphone insertion reroutes the WM8960-family codec in software (R26 power `0x19C` speaker → `0x1E0` headphone, class-D speaker outputs powered down); the codec's own jack-detect (R24 HPSWEN) is never enabled. The QEMU model defaults to no headphones / no ext mic (`switch headphone|extmic on` in dm5ctl); LS-100 keeps GIO 4 as HOLD — the pin assignment is per-board.

### Audio PCM0 (`0x400D0000`), DMAC (`0x40090000`) & SPXK701 DSP OMF HLE
- **PCM0 + DMAC:** DMAC ch `0x0C` (TX) / ch `0x19` (RX) use a **2-deep hardware DMA queue** (`CH_STATUS` at `+0x0004`: bits `0..15` active, `16..31` queue full) checked by `FUN_30218514`. PCM0 always outputs **44.1 kHz, 16-bit LE stereo** (`4096 B` = 23.22 ms per DMA slot, paced at exact sample-rate phase in `olympus_dm5.c`).
- **SPXK701 DSP IPC (`0x31796FF0`, 3 channels, stride `0x68`):**
  - Per-channel descriptor: `+0x04` `tx_hdr`, `+0x08` `rx_hdr`, `+0x14` `tx_data`, `+0x3C` `rx_data`.
  - Trigger/status: `0xC002003C` bits `0..2` = ARM→DSP send, bits `3..5` = ARM RX ACK; `0xC002C030` = DSP IPC status; `0xC002005C` = IPC IRQ clear (AINT IRQ 3).
  - Header `h0`: bits `11:8` = module ID, bit `14` (`0x4000`) = required Media Engine reply flag (`FUN_300403b0`), bit `15` (`0x8000`) = async event (`9` = `EmptyBufferDone`, `10` = `FillBufferDone`), bits `31:16` = status/event ID; `h1 & 0xFFFF` = payload word count.
- **Voice Guidance TTS Pipeline:**
  - `TTSCNT` (`FUN_3015c5f6`) loads strings from `B:/SYSTEM/OL_GUIDE/{EN,JP,...}/guide.xml`, synthesizes 16 kHz mono PCM via Nuance Vocalizer Mobile v5 on ARM, sends 1280-byte (`0x500`) chunks (`FUN_300473c0`) to SPXK701 ch2 **`OMX.NEC.EL.SRC`** (module `3`, version `0x00053001`), collects 44.1 kHz mono output (`FUN_300472a2`), expands mono → stereo (`FUN_30068a04`), and submits to `PCM0` (`FUN_30219dbe`).
  - `olympus_dm5.c` implements `OMX.NEC.EL.SRC` (phase-continuous linear resampler) and `OMX.NEC.EL.DVM` (module `6`, pass-through) in HLE.
