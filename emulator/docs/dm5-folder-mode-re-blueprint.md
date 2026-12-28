# Olympus DM-5 (v1.51) Reverse Engineering Report & C Overlay SDK Blueprint

**Target binary:** `res251.bin` (`t2020_firm.bin`, 14,619,660 B, SHA-256 `d61c30b2bd1973f9ae43f72286cad16d26bb79fbfaa09bf3d64e9306ebcd640b`)  
**Goal:** Add a new Main Menu mode for arbitrary folder browsing, audio playback, and audio recording across internal user storage (`C:`) and external microSD (`D:`), with full Nuance Voice Guidance TTS support.

---

## Executive Summary & Key Discoveries

1. **Both Playback and Recording Are 100% Decoupled from `DTBase`:**
   - **Playback (`aud_ctrl_api.c`):** `AudCtrlRenderFile` (`0x3021903e`) opens **any UTF-16LE file path** on `C:/` or `D:/` directly (supporting WAV, MP3, and WMA via `wav_reader.c`, `mp3_reader.c`, `asf_reader.c`) and builds the full SPXK701 DSP filter chain (EQ, Noise Cancel, Euphony, playback speed) with **zero `DTBase` dependency**.
   - **Recording (`aud_rec` / `AudEnc`):** `FUN_30033330` (`AudRec_Start`) accepts an arbitrary `pathname` and `filename` on `C:/` or `D:/` for WAV, MP3, and WMA, handling Wolfson codec clock/mic setup automatically. Crucially, `FUN_30033468(&out_time, 0x80)` **already has a built-in code path (`mode == 0x80` or `0x200`) that stops and finalizes recording while skipping `DTBase` registration** (`FUN_301ba1a0` instead of `FUN_301b99ae`).
2. **Dynamic Voice Guidance TTS Exists Out of the Box:**
   - `TTSCNT` exposes `FUN_30212fca(const uint16_t *utf16, int char_len)` which synthesizes **arbitrary dynamic UTF-16LE strings** (folder names, filenames, custom menu titles) via Nuance Vocalizer Mobile v5 and automatically drops stale queued utterances during rapid scrolling.
3. **Clean SDRAM Carve-Out with Zero MMU Changes:**
   - The static L1 page table at `0x30DEC000` maps all 56 MiB of cached SDRAM (`0x30000000–0x337FFFFF`) as **privileged RWX + write-back cacheable (`AP=1, TEX=4, C=0, B=1, XN=0`)**.
   - The upper bound of the 28 MiB cached OS heap (`0x31C00000–0x337FFFFF`) is set by a **single literal** at `0x30000284` (`0x33800000`). Lowering it (e.g., to `0x33600000` or `0x33400000`) safely carves out **2–4 MiB** for our linked C overlay with zero page-table changes.
4. **Native GEAL UI Reuse:**
   - Every screen in the DM-5 is a `GealStageCallbacks` struct looked up by Stage ID in `FUN_30207410` (`stage_id -> callbacks`), paired with a visual widget layout in `FUN_3021b334`.
   - `Home.c` (`0x301b7a4c–0x301b89a8`) is compact and clean to hook, and `Stage 0x0E` (`PictureBrowser`) already provides a native 10-row scrollable file/folder list layout with title header (`0x3057`), list widget (`0x8009`), icons, status bar, softkeys, and dynamic UTF-16LE label rendering (`FUN_30215d0c`).

```mermaid
flowchart LR
    Boot["Dual-Boot Slot 2<br/>(F1 at power-on)"] --> Stock["Stock v1.51 SDRAM Image<br/>0x30000000..0x30DF040B"]
    Boot --> Overlay["Linked C Overlay (GCC)<br/>0x33600000..0x337FFFFF"]
    Stock -- "Home.c & Stage Hooks" --> Overlay
    Overlay -- "GEAL List / UTF-16 Text" --> GEAL["GEAL UI & USRAPP"]
    Overlay -- "FindFirst/Next/Close, fsremain" --> FAT["Thread-Safe FAT (C: / D:)"]
    Overlay -- "AudCtrlRenderFile/Run/Stop" --> Play["aud_ctrl / SPXK701 DSP"]
    Overlay -- "FUN_30033330 + FUN_30033468(0x80)" --> Rec["AudEnc / Wolfson Mic"]
    Overlay -- "FUN_30212fca / FUN_302133f8" --> TTS["TTSCNT (Nuance Vocalizer)"]
    FAT -. "Bypassed!" .- DTBase["DTBase (untouched)"]
```

---

## 1. Memory Map, MMU, Boot Integration & ABI

### Verified SDRAM Layout (from `sdram_reset_vector_target` @ `0x300000e0`)

| Address Range | Size | Mapping (`0x30DEC000`) | Role |
|---|---:|---|---|
| `0x30000000–0x304316DF` | 4.20 MiB | `AP=1 TEX=4 B=1 XN=0` | Stock ARM/Thumb code & literals |
| `0x304316E0–0x30DA6FFF` | 9.46 MiB | `AP=1 TEX=4 B=1 XN=0` | Stock RODATA, GEAL layouts, resources |
| `0x30DA7000–0x30DF040B` | 293 KiB | `AP=1 TEX=4 B=1 XN=0` | Stock RW `.data`, L1 (`0x30DEC000`) & L2 (`0x30DF0000`) templates |
| `0x30DF040C–0x317E4398` | 9.95 MiB | `AP=1 TEX=4 B=1 XN=0` | Stock `.bss` (zeroed at boot) |
| `0x317E4398–0x31AE43DF` | 3.00 MiB | `AP=1 TEX=4 B=1 XN=0` | Static reserved area (aligned up from `0x31AE43E0` to `0x31B00000`) |
| `0x31B00000–0x31BFFFFF` | 1.00 MiB | `AP=1 TEX=4 B=1 XN=0` | Active L1 (`+0x0000`, 16 KiB) & L2 (`+0x4000`, 1 KiB) tables + kernel |
| `0x31C00000–0x335FFFFF` | **26.00 MiB** | `AP=1 TEX=4 B=1 XN=0` | OS cached heap (after patching `0x30000284`: `0x33800000` → `0x33600000`) |
| **`0x33600000–0x337FFFFF`** | **2.00 MiB** | **`AP=1 TEX=4 B=1 XN=0`** | **Custom C Overlay (`.text`, `.rodata`, `.data`, `.bss`)** |
| `0x33800000–0x33FFFFFF` | 8.00 MiB | `AP=1 TEX=1 C=0 B=0 XN=0` | Uncached DMA rings, LCD framebuffers, DSP IPC (`FUN_3008de70`) |

> [!IMPORTANT]
> `0x33800000` appears only **twice** in the entire firmware: `0x30000284` (cached heap upper bound) and `0x3008df50` (uncached DMA allocator base in `FUN_3008de70`). Patching only `0x30000284` shrinks the cached heap cleanly without affecting uncached DMA/LCD/DSP memory.

### Overlay Boot Loading Strategy (Slot 2)
Because `build_dualboot_image.py` loads Slot 2 as one contiguous raw SDRAM payload up to 48 MiB:
1. Append the compiled overlay binary (`.text + .rodata + .data`) to the stock Slot 2 image at file offset `0xDF040C` (immediately after stock `0x30DF040B`), or store it with a small header at the end of Slot 2.
2. In a tiny Slot 2 entry trampoline (before `sdram_reset_vector_target` zeroes BSS at `0x30DF040C`), copy the overlay from `0x30DF040C` → `0x33600000`, zero the overlay's `.bss`, clean/invalidate caches (or run before MMU/cache enable—caches are still off at `0x30000000` entry!), and jump to `0x300000e0`.
3. Install C hook trampolines directly in the Slot 2 image at build time (by a deterministic Python patcher consuming the overlay's `.elf` symbol table).

### Compiler, ISA & ABI Requirements
- **Codebase composition:** 20,708 functions (**9,335 ARM** + **11,373 Thumb-1**), built originally with ARM RVCT/RealView (`__ARM_common_switch8` at `0x3013651c`).
- **Toolchain flags:** `-march=armv6k -mcpu=arm1176jzf-s -mabi=aapcs -mthumb-interwork -mfloat-abi=soft -fno-builtin -ffreestanding -Os` (note: check whether any boundary function passes floating-point args; none of the identified UI/FS/Audio/TTS boundary APIs take `float`/`double`).
- **Thumb interworking:** Every Thumb function pointer stored in data tables or invoked via `bx`/`blx` MUST have **bit 0 set (`addr | 1`)**. Define symbols in `symbols.ld` with `| 1` for Thumb functions (or declare `type %function` appropriately) so GCC emits `blx` veneers automatically.
- **Task stack limits (CRITICAL):**
  - `USRAPP` (`0x30da82ec`, entry `0x300844f5`, prio `20`): **4 KiB stack (`0x1000`)**
  - `TTSCNT` (`0x30da821c`, entry `0x300472a3`, prio `47`): **4 KiB stack (`0x1000`)**
  - `KEYCNT` (`0x30da7960`, entry `0x30027cdb`, prio `20`): **1 KiB stack (`0x400`)**
  - **Rule:** Never place `512 B` path buffers, `FindFirst` contexts (`~1.5 KiB`), or directory entry arrays on the `USRAPP` stack! Place them in the overlay's static `.bss` (`0x33600000+`) or allocate via `firmware_malloc` (`0x3012e588`).

---

## 2. Main Menu (`Home.c`) & GEAL UI Architecture

### How `Home.c` Works (`0x301b7a4c–0x301b89a8`)
- **Stage Descriptor (`0x30c8e8b4`):**
  ```c
  typedef struct {
      void (*on_enter)(void);                // +0x00: 0x301b7e5f
      void (*on_exit)(void);                 // +0x04: 0x301b7ead
      void (*on_event)(void *ev);            // +0x08: 0x301b88b5
      void *reserved[3];                     // +0x0C..+0x17
      int  (*on_stage_msg)(int msg, ...);    // +0x18: 0x301b88ef
  } GealStageCallbacks;
  ```
- **Model & Simple-Mode Selection:**
  - `FUN_301588c4()` returns hardware model code (`0x241` = DM-3/4, non-`0x241` = DM-5).
  - `FUN_30158814()` returns Simple Mode flag (`1` = Simple Mode, `0` = Standard Mode).
  - `FUN_301b7bc8()` returns item count: DM-5 Standard = **7** (`Recorder, Music, Podcast, Book, Picture, Calendar, Settings`), DM-5 Simple = **6** (`Recorder, Music, DAISY, Text, Calendar, Settings`).
  - `FUN_301b7bee(int idx)` maps menu index → item ID (`1..9`).
  - `FUN_301b7b22(int idx)` maps menu index → Voice Guidance `guide.xml` ID.
- **Home Menu Rendering & Important Viewport Cap Bug to Fix:**
  - List widget ID: **`0x8001`**.
  - Visible text label widgets (`0x30c8e8b4 + 0x1c`, 7 slots): `0x3002..0x3008`.
  - Visible unselected/selected icon widget pairs (`0x30c8e8b4 + 0x2a`, 7 pairs): `(0x501a, 0x501b) .. (0x5026, 0x5027)`.
  - **Catch:** In `FUN_301b7cb8()` (redraw), the loop runs `for (i = 0; i < count; i++)` without clamping `count` to `7` (unlike `FUN_301b7c3c` which clamps to `7`). When expanding DM-5 Standard Mode from `7 → 8` items, our hooked redraw function MUST clamp the visible row loop to `min(count, 7)` (while `FUN_30217eea(0x8001)` handles the scroll offset cleanly!).
- **Mode Launch Dispatch:**
  - `FUN_301b865a(short *ev)`: handles `ev[0] == 8` (key event), `ev[1]` = key ID (`2`=UP, `3`=DOWN, `6`=OK, `0xB`=REC, etc.). Unhandled events fall through to **`FUN_30207ecc(ev)`** (system handler for HOLD, USB connect, low battery, auto-sleep, power-off).
  - `FUN_301b7ffe(ev)` (and Simple-mode dispatch): switches on selected index (`FUN_30216e14(0x8001)`) and calls mode entry (`FUN_30207928(mode_id)` + `TrgtCtrlChangeStage(0, stage_id, 1)`).

### Master GEAL Stage Factory & Dynamic Widget APIs

| Address | Thumb | Role / Signature |
|---|---|---|
| `0x30207410` | `0x30207411` | `int GetStageCallbacks(uint16_t stage_id, GealStageCallbacks **out)` — **Hook point** to inject our custom screen callbacks! |
| `0x30214e82` | `0x30214e83` | `int TrgtCtrlChangeStage(int zero, uint16_t stage_id, int flag)` — Switch active GEAL stage (calls `FUN_3021b334(stage_id)` for layout) |
| `0x3020791e` | `0x3020791f` | Wrapper for `TrgtCtrlChangeStage` |
| `0x30207928` | `0x30207929` | `int SetActiveAppMode(uint16_t mode_id)` (stores current/previous mode at `0x315c5440 + 8/+10`) |
| `0x30215074` | `0x30215075` | `int TrgtCtrlRedraw(int layer_id)` — Commit screen redraw to LCD |
| `0x30207ecc` | `0x30207ecd` | `int DefaultSystemEventHandler(short *ev)` — Call for unhandled events (HOLD, USB, battery, power) |
| `0x30215ea6` | `0x30215ea7` | `int GealGetTextEncoding(void)` — Returns active text encoding ID |
| `0x30215d70` | `0x30215d71` | `void GealSetLabelEncoding(uint16_t widget_id, int enc)` |
| `0x30215eee` | `0x30215eef` | `void GealNormalizeText(uint16_t *dst, const uint16_t *src, int enc)` |
| `0x30215d0c` | `0x30215d0d` | **`void GealSetLabelUTF16(uint16_t widget_id, const uint16_t *utf16)`** — Sets arbitrary dynamic UTF-16LE text on any label! |
| `0x30215cba` | `0x30215cbb` | `void GealSetLabelStringID(uint16_t widget_id, int str_id)` — Sets built-in localized string ID |
| `0x30215a3a` | `0x30215a3b` | `void GealSetLabelColor(uint16_t widget_id, uint32_t color, int flag)` (`FUN_30218b06(5)`=selected, `(3)`=normal) |
| `0x302166ba` | `0x302166bb` | `void GealWidgetShow(uint16_t widget_id, int flags)` |
| `0x30216640` | `0x30216641` | `void GealWidgetHide(uint16_t widget_id, int flags)` |
| `0x30217d2c` | `0x30217d2d` | `void GealListClear(uint16_t list_id)` |
| `0x30217ab4` | `0x30217ab5` | `void GealListAddItem(uint16_t list_id)` |
| `0x302178fe` | `0x302178ff` | `void GealListMoveCursor(uint16_t list_id, int dir)` (`1`=up, `2`=down) |
| `0x30216de2` | `0x30216de3` | `void GealListSetCursor(uint16_t list_id, int idx)` |
| `0x30216e14` | `0x30216e15` | `int GealListGetCursor(uint16_t list_id)` |
| `0x30217eea` | `0x30217eeb` | `int GealListGetScrollTop(uint16_t list_id)` |
| `0x30217cc6` | `0x30217cc7` | `int GealListGetCount(uint16_t list_id)` |

> [!TIP]
> **Reusing `Stage 0x0E` (`PictureBrowser`) Layout:** Instead of hand-crafting binary GEAL layout resources, our custom mode can set a flag (`g_folder_mode_active = 1`) and transition to `Stage 0x0E`. When `GetStageCallbacks(0x0E)` is hooked, it returns our custom `GealStageCallbacks` table while `FUN_3021b334(0x0E)` loads the native 10-row scrollable file browser layout (`0x3057` header bar, `0x8009` 10-row list, `0x30c9cef8+0x1c` 10 label IDs, `+0x30` 10 icon pairs, `0x4001–0x4003` F1/F2/F3 softkeys, and full status bar).

---

## 3. Filesystem & Storage (`C:` Internal eMMC & `D:` microSD)

### Thread-Safe Low-Level FAT APIs (Auto-locked via global mutex at `0x30dab754`)
All UTF-16LE APIs support **FAT32 Long File Names (LFN) up to 255 UTF-16 code units (`< 0x100`)**.

| Address | Thumb | Role / Signature |
|---|---|---|
| `0x30147406` | `0x30147407` | `void *firmware_fopen(const char *path, const char *mode)` (ASCII) |
| `0x30147458` | `0x30147459` | `void *firmware_wfopen(const uint16_t *path, const uint16_t *mode)` (UTF-16LE) |
| `0x301474c4` | `0x301474c5` | `int firmware_fclose(void *fp)` |
| `0x301474ea` | `0x301474eb` | `size_t firmware_fwrite(const void *buf, size_t sz, size_t n, void *fp)` |
| `0x3014752e` | `0x3014752f` | `size_t firmware_fread(void *buf, size_t sz, size_t n, void *fp)` |
| `0x30147a7a` | `0x30147a7b` | `int firmware_fseek(void *fp, long off, int whence)` |
| `0x301475b4` | `0x301475b5` | `int fat_find_first_a(const char *pattern, uint32_t attr, void *ctx)` (ASCII; internal ctx at `+0x224`) |
| `0x30147668` | `0x30147669` | **`int fat_find_first_w(const uint16_t *pattern, uint32_t attr, FatFindCtxW *ctx)`** (UTF-16LE; returns `0` on hit, `-1` on end/err) |
| `0x30147830` | `0x30147831` | **`int fat_find_next_w(FatFindCtxW *ctx)`** (UTF-16LE; returns `0` on hit, `-1` on end) |
| `0x301478e6` | `0x301478e7` | **`void fat_find_close_w(FatFindCtxW *ctx)`** (`FUN_301e7c34(ctx + 0x440)`) |
| `0x301478d8` | `0x301478d9` | `void fat_find_close_a(void *ctx)` (`FUN_301e7c34(ctx + 0x224)`) |
| `0x301481ce` | `0x301481cf` | `int fat_stat_w(const uint16_t *path, void *stat_buf)` (UTF-16LE `stat`) |
| `0x3014829a` | `0x3014829b` | `int fat_remove_w(const uint16_t *path)` (UTF-16LE delete/unlink via `FUN_301e6ba4`) |
| `0x301478f4` | `0x301478f5` | `int fat_mkdir_w(const uint16_t *path)` (UTF-16LE `mkdir` via `FUN_301e6d54`) |
| `0x30139a38` | `0x30139a39` | `void str_to_utf16(uint16_t *dst, const char *src, int max1, int max2, int flags)` |
| `0x3013999c` | `0x3013999d` | `uint32_t utf16_len(const uint16_t *s)` |

**Verified `FatFindCtxW` Layout (`~0x5B0` bytes — allocate in `.bss` or heap, NOT stack!):**
- `+0x000` (`uint8_t`): FAT attribute (`0x10` = directory, `0x02` = hidden, `0x04` = system)
- `+0x002` (`uint16_t`): FAT time
- `+0x004` (`uint16_t`): FAT date
- `+0x008` (`uint32_t`): file size in bytes
- `+0x00d` (`char[13]`): **8.3 short name (ASCII)**
- `+0x01a` (`char[...]`): LFN in internal FAT encoding
- `+0x224` (`uint16_t[13]`): 8.3 short name (UTF-16LE)
- `+0x23e` (`uint16_t[256]`): **Long File Name (UTF-16LE)**
- `+0x440` (`byte[0x160]`): Internal FAT search handle (passed to `fat_find_close_w`)

### High-Level Async FS Task APIs & SD Card (`D:`) Detection
- **`FUN_30163cd2(char drive_letter, uint32_t out[3])` (`fsremain`):** Returns free/total cluster info for `'C'` or `'D'`.
- **`FUN_30163b14` (`fssrch`):** Sorted directory search up to 1,000 entries (`0x20c` B stride, UTF-16LE name at `+9`). Direct `fat_find_first_w`/`next_w` is preferable for arbitrary nesting and custom filtering (e.g., showing folders + playable audio files without a 1,000-entry RAM spike).
- **SD Card (`D:`) Presence & Mount Status:**
  - `FUN_3016d2be()` (`0x3016d2bf`): Hardware SD card-detect (`1` = microSD inserted).
  - `*(volatile uint32_t *)0x30daa994`: Mounted volume bitmask — **bit `0` (`0x1`) = `D:` microSD mounted**, **bit `1` (`0x2`) = `C:`/`B:`/`A:` eMMC mounted**.
  - `FUN_30157e04()`: User's preferred default storage (`0` = `C:`, `1` = `D:`).
- **Safety boundary:** Strictly restrict browsing/recording roots to **`C:/`** and **`D:/`** (never expose `A:/` raw firmware or `B:/` hidden system partition, and filter out hidden/system directories like `C:/System` or `DTBase` index files by default).

---

## 4. Arbitrary-Path Playback (`aud_ctrl_api.c`)

`aud_ctrl_api.c` sits directly below `aud_ply_op.c` and operates purely on **UTF-16LE file paths** (`WAV`, `MP3`, `WMA`), completely independent of `DTBase`.

### Verified `aud_ctrl_api.c` Function Table

| Address | Thumb | Original Symbol (from UTF-16LE logs) | Role |
|---|---|---|---|
| `0x30218ed4` | `0x30218ed5` | `AudCtrlSetCodecClock(int mode, uint32_t sr)` | Switch codec clock (`0, 48000` vs `1, 44100`), bracketed by `FUN_30160504(1)` / `FUN_30160504(0)` |
| `0x3021903e` | `0x3021903f` | **`AudCtrlRenderFile(const uint16_t *utf16_path, int notify_mbx, AudCtrlOpts *opts, void **out_handle)`** | Opens any WAV/MP3/WMA path, builds DSP filter graph, returns handle |
| `0x302199a8` | `0x302199a9` | `AudCtrlSetNotifyMbx(void *handle, int mbx_id)` | Register T-Kernel mailbox for async EOF / error notifications |
| `0x30219c4a` | `0x30219c4b` | **`AudCtrlRun(void *handle)`** | Start / resume playback |
| `0x30219cc6` | `0x30219cc7` | **`AudCtrlPause(void *handle)`** | Pause playback |
| `0x30219d42` | `0x30219d43` | **`AudCtrlStop(void *handle)`** | Stop playback |
| `0x30219ec2` | `0x30219ec3` | **`AudCtrlSetPosition(void *handle, ...)`** | Seek to millisecond offset |
| `0x3021a11e` | `0x3021a11f` | `AudCtrlSetSpeed(void *handle, int speed_pct)` | Adjust playback speed (50%–200%) |
| `0x30219838` | `0x30219839` | **`AudCtrlCloseHandle(void *handle)`** | Close file & release DSP filter chain |

**Required System-Controller Handshake (from `FUN_3013e000`):**
1. Before opening: stop any active TTS (`FUN_302133f8()`), notify system controller `FUN_30131320(1, 0x20000)` and wait `tk_wai_flg(*0x30da..., 1, 0x11, &flgptn)`.
2. Populate `AudCtrlOpts` from user's current playback settings (`FUN_301584d0()`, `FUN_3014964c()`, `FUN_301495d8()`, `FUN_3014960e()`, `FUN_30149866()`).
3. Call `AudCtrlRenderFile` → `AudCtrlRun`.
4. On stop/close: `AudCtrlStop` → `AudCtrlCloseHandle` → restore 44.1 kHz clock if needed → release system controller via `FUN_30131320(1, 2)` + wait flag `0x10`.

---

## 5. Arbitrary-Path Recording (`AudRec` / `AudEnc`)

Recording is cleanly layered: `aud_rec_op.c` (`FUN_301b94b8`) resolves `DTBase` folder IDs (`FOLDER_A..E`) into a plain `pathname` + `filename`, then calls **`FUN_30033330(&rec_params)`** which is completely path-driven.

### Verified Recording Control Functions

| Address | Thumb | Role / Signature |
|---|---|---|
| `0x30033330` | `0x30033331` | **`int AudRec_Start(const AudEncStartReq *req)`** — Waits for TTS/beeps, locks system controller (`0x10000`), sets codec sample rate & mic/low-cut/zoom settings (`FUN_3015979c`, `FUN_3016128c`), and starts `AudEnc` (`FUN_3001931c` opcode `1`) |
| `0x30033468` | `0x30033469` | **`int AudRec_Stop(uint64_t *out_time, int mode)`** — Sends `AudEnc` opcode `3` (flush & close), restores 44.1 kHz clock, releases system controller. **Pass `mode = 0x80` (or `0x200`) to call `FUN_301ba1a0()` and skip `DTBase` registration completely!** |
| `0x30033554` | `0x30033555` | **`int AudRec_Pause(uint64_t *out_time)`** — Sends `AudEnc` opcode `4` |
| `0x3003358c` | `0x3003358d` | **`int AudRec_Resume(uint64_t *out_time)`** — Sends `AudEnc` opcode `5` |
| `0x3001931c` | `0x3001931d` | `int AudEnc_SendCmd(AudEncCmd *cmd, uint64_t *resp)` — Raw `AudEnc` task mailbox RPC (`0x30da8f08`) |
| `0x301595f0` | `0x301595f1` | `uint32_t GetUserRecFormat(void)` — `0`=WAV/PCM, `1`=WMA, `2`=MP3 |
| `0x3015961a`/`644`/`67a` | `+1` | Quality/bitrate/sample-rate getters for WAV / WMA / MP3 |

### Verified `AudEncStartReq` Struct Layout (`0x168` bytes, verified from `FUN_3016f814` & `FUN_301b94b8`)
```c
typedef struct __attribute__((packed)) {
    uint64_t max_time_sec;   // +0x00: Max recording duration (computed from fsremain)
    uint32_t bitrate_kbps;   // +0x08: Bitrate in kbps (FUN_3016f814 multiplies by 1000 -> bps)
    uint32_t samplerate_hz;  // +0x0C: e.g. 44100, 48000, 22050, 16000, 8000
    uint8_t  _pad10[0x0C];   // +0x10..+0x1B: zero
    uint16_t channels;       // +0x1C: 1 = mono, 2 = stereo
    uint16_t format;         // +0x1E: 4 = WAV/PCM, 1 = WMA, 2 = MP3
    uint16_t _pad20;         // +0x20: 0
    uint16_t sub_opt1;       // +0x22: VCVA/option (0 default)
    uint16_t sub_opt2;       // +0x24: 1 calls FUN_30033efc(0)
    char     filename[0x40]; // +0x26: Output filename, e.g. "261228-0001.mp3"
    char     pathname[0x100];// +0x66: Target directory WITHOUT trailing slash, e.g. "D:/Notes/Sub"
    uint8_t  _pad166[0x02];  // +0x166..+0x167
} AudEncStartReq;            // Total: 0x168 bytes
```

> [!WARNING]
> **Non-ASCII Folder Path Caveat in `AudEnc` (`FUN_3016f742`):**
> `FUN_3016f742` opens the output file by converting `pathname` (`+0x66`) and `filename` (`+0x26`) from 8-bit text to UTF-16LE via `FUN_30139a38`, joining them with `/`, and calling `firmware_wfopen` (`0x30147458`).
> - For any **ASCII folder path** (e.g., `D:/Meetings/2026`), `AudEncStartReq` works untouched.
> - For **non-ASCII / Unicode folder names** (e.g., accented or CJK folders), either pass the folder's **FAT 8.3 short-name path** (which is always pure ASCII and already returned by `FatFindCtxW` at `+0x00d`!) or install a 10-line hook on `FUN_3016f742` to read a UTF-16LE path buffer from our overlay when active. Using the 8.3 path or hooking `FUN_3016f742` makes arbitrary Unicode folders 100% lossless.

---

## 6. Voice Guidance (Nuance Vocalizer TTS) APIs

`TTSCNT` (`FUN_3015c5f6`, mailbox `0x30da8f34`, task `0x30da8d24`, MPF `0x30da8db0`) natively supports **both** static `guide.xml` IDs and **arbitrary runtime UTF-16LE strings**:

| Address | Thumb | Role / Signature |
|---|---|---|
| `0x30158162` | `0x30158163` | `uint8_t IsVoiceGuidanceEnabled(void)` (`1` = ON, `0` = OFF) |
| `0x3021d2ea` | `0x3021d2eb` | `int VoiceGuideOrBeep(uint16_t guide_id, int fallback_beep_mask)` — Speaks `guide.xml` ID if TTS enabled, else plays beep (`-1` = silent) |
| `0x30212f6e` | `0x30212f6f` | `int TTS_SpeakGuideID(uint16_t bank, uint16_t guide_id)` (opcode `1`) |
| `0x30212fca` | `0x30212fcb` | **`int TTS_SpeakUTF16(const uint16_t *utf16, int char_len)`** (opcode `2`) — Allocates copy, speaks arbitrary UTF-16LE text via Nuance Vocalizer (auto-skips if a newer TTS message is queued!) |
| `0x3021305c` | `0x3021305d` | `int TTS_SpeakUTF16_Alt(const uint16_t *utf16, int char_len)` (opcode `9`) — Same queue behavior, alternate reading mode |
| `0x30213220` | `0x30213221` | `int TTS_SpeakUTF16_Force(const uint16_t *utf16, int char_len)` (opcode `8`) — Speaks UTF-16LE via `FUN_3015c36c` even when standard guide state blocks |
| `0x302133f8` | `0x302133f9` | **`int TTS_Stop(void)`** (opcode `7`) — Immediately interrupts/cancels current speech |

> [!TIP]
> Because `TTSCNT` checks `tk_ref_mbx()` before speaking opcodes `2` and `9` and skips superseded messages, rapid UP/DOWN scrolling through a 200-item folder will feel snappy and responsive without speech lag piling up. Call `TTS_Stop()` on cursor move and then `TTS_SpeakUTF16()` for the newly focused folder/filename.

---

## 7. Built-In UART0 Debug Shell Integration (Testing Superpower)

The master UART0 shell command table at `0x30438d1c–0x30438f0c` (`{ fn_ptr, char *name }`) and sub-command registration helper (`FUN_3012f8b8`) let our C overlay register a custom shell command (e.g., `fmode status|ls|play|rec|stop`). This enables **fully automated QEMU E2E tests** via `dm5ctl.py shell` alongside live LCD screenshot and audio capture!

---

## 8. Key Risks, Edge Cases & Verification Gaps to Plan For

1. **QEMU Emulator Codec/Mic Gap:**
   - As documented in [dm5-hardware-spec.md](dm5-hardware-spec.md), QEMU currently HLE-emulates `OMX.NEC.EL.SRC` and `OMX.NEC.EL.DVM` (for TTS), not `OMX.NEC.EL.MP3D`/`MP3E`/WMA codecs or live PCM0 RX microphone capture.
   - **Impact:** Menu integration, GEAL UI, dynamic TTS speech, `C:`/`D:` folder browsing, file ops, and state machines can be 100% automated in QEMU; actual MP3/WMA/WAV codec playback and mic recording must either be tested on physical DM-5 hardware (safely via Slot 2) or backed by adding minimal WAV/PCM0-RX HLE in `olympus_dm5.c`.
2. **Interrupting System Events During Playback or Recording:**
   - Our custom stage's `on_event` handler MUST cleanly stop/finalize active recording (`AudRec_Stop(&t, 0x80)`) or playback (`AudCtrlStop` + `AudCtrlCloseHandle`) before delegating to `DefaultSystemEventHandler` (`FUN_30207ecc`) on: **USB attach** (so FAT handles are closed before USB MSC mounts `C:`/`D:` to PC), **power-off**, **low battery**, and **microSD (`D:`) hot-removal**!
3. **Cross-Compiler Setup:**
   - Neither Windows `PATH` nor sandboxed WSL currently exposed `arm-none-eabi-gcc` in our environment check (`clang.exe` from the Swift toolchain is present on Windows, or `arm-none-eabi-gcc` can be installed cleanly on Windows / WSL2). Before starting implementation, confirm your preferred ARM EABI toolchain (`arm-none-eabi-gcc` recommended for bare-metal ARMv6 + Thumb-1 interworking).
4. **Recording Filename & Settings Strategy:**
   - Mirror stock naming (`<prefix>YYMMDD-NNNN.<ext>` using RTC `FUN_30131d9a` and collision check via `fat_stat_w` in the current folder) and honor stock recording settings (`GetUserRecFormat` + quality getters), while persisting our new mode's own state (last visited drive/folder, sort order) in an isolated file such as `C:/System/dm5mod.cfg`.
5. **Small Remaining Detail to Confirm During PoC:**
   - Verify exact `AudCtrlSetPosition` / `AudCtrlGetPosition` arguments and EOF notification mailbox message format (a 5-minute check in `FUN_301d84a2` / `FUN_301d8d1a` during the playback milestone).
   - Verify `FUN_301641ac` / `AudRec` live elapsed-time & peak-level meter readouts (`FUN_30141cec` / `AudEnc` status at `0x3016f980`) so the recording screen shows real-time elapsed time and level bars.

---

## Recommended Implementation Phases

1. **Phase 0 — C Overlay Build & Boot PoC:** Set up `arm-none-eabi-gcc` + `symbols.ld` + `0x33600000` carve-out + Slot 2 packer; register a custom UART0 shell command + dummy Main Menu entry ("Folder Browser") and verify in QEMU (`boot=sram` + `F1`) and on physical DM-5.
2. **Phase 1 — Arbitrary Folder Browser (`C:` & `D:`) + Voice Guidance:** Hook `Stage 0x0E` with our C `GealStageCallbacks`, list `C:/` and `D:/` (when mounted), support arbitrary folder depth, `OK` to enter folder, `STOP`/`LEFT` to go up, and dynamic Nuance TTS announcement of every folder & filename.
3. **Phase 2 — Arbitrary-Folder Playback:** Wire `OK` on audio files (`.wav`, `.mp3`, `.wma`) to `AudCtrlRenderFile` / `AudCtrlRun` / `AudCtrlPause` / `AudCtrlStop` / `AudCtrlSetPosition` / `AudCtrlCloseHandle` with PLAY LED, EOF auto-advance/stop, and volume/speed support.
4. **Phase 3 — Arbitrary-Folder Recording:** Wire `REC` in any browsed folder on `C:` or `D:` to `AudRec_Start` (`FUN_30033330`) / `AudRec_Pause` / `AudRec_Resume` / `AudRec_Stop(&t, 0x80)` with `fsremain` space check, collision-free naming, REC LED, elapsed timer, and graceful flush on low-battery / USB / power-off / SD removal.
5. **Phase 4 — Polish & File Ops (Optional):** New folder (`fat_mkdir_w`), delete file/folder (`fat_remove_w`), last-folder persistence (`C:/System/dm5mod.cfg`), and Simple Mode support.
