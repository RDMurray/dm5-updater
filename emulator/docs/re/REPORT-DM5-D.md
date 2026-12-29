# REPORT-DM5-D — Olympus DM5 firmware: load base, MMU, and how strings are really referenced

**Agent:** DM5-D. **Date:** 2026-11-26 (evening). **Status:** complete.
**Task:** test Robbie's challenge — *"if strings aren't addressed by their absolute
addresses you must be assuming the wrong load address for the image or there's an mmu
involved"* — and, with the corrected model, re-hunt the SCSI dispatch.

**Headline verdict: Robbie was right on both counts, and the real story is a third
mechanism on top.** The load base DM5-B derived (0xFFFF0000-wrap) is **wrong** — its
sole evidence, the "one genuine xref", is a Ghidra artefact plus a coincidence (§2).
The image's data is addressed at **0x30000000 (SDRAM)**, by a large margin on a
rigorous pool census (§1). The MMU **is** involved — there is real CP15 MMU code,
including a per-address-space TTBR setter and an MMU-disable-and-jump sequence (§3).
And the reason strings have no absolute-address references is that they are **never
referenced by address at all**: they are referenced by **numeric message ID**
(0x2701) posted to a T-Kernel mailbox, and data is reached by **base register +
offset** (§4). The code is also mostly **Thumb**, not all-ARM, and 78% of it sits
outside any function — which is why DM5-B's function-based searches missed so much
(§5). The SCSI dispatch is **still not found**, but now the reason is understood:
calls go through RAM vtables and task tables, not static call graphs (§6).

Work was done in a **copy** of DM5-B's Ghidra project
(`~/workspace/agent-trees/run-DM5-D/ghidra_proj/`, program `part2_main.bin`);
the original project was not written to (sibling agent DM5-C works there).

---

## 1. Load-base verdict: the image's data is at 0x30000000, not 0xFFFF0000

### 1.1 Method (rigorous version of DM5-B's test)

DM5-B tested 14 strings. I tested **every word the code actually loads**:
a Ghidra script enumerated all memory references from every disassembled
instruction and read the dword at each referenced address — the true literal-pool
set (227,659 memory references, 151,343 distinct pool words). I then scored
candidate bases by how many pool values are genuine pointers into the image body,
excluding small constants (< 0x10000) and MMIO. A genuine pointer must satisfy
`(V − B) mod 2³² ∈ [0x10000, 0xDA0000)` (the image body). Loads were restricted
to the first code run (VA < 0x480000) to exclude mis-decoded data regions:
11,731 pool refs, 6,648 distinct values.

### 1.2 Scores (genuine image-body pointer pools, first-code-run loads only)

| Base | Genuine pointers | Comment |
|---|---|---|
| **0x30000000** | **2,540** | clear winner, 8× the next |
| 0xFFFF0000 (wrap, DM5-B) | 306 | tied with base 0 |
| 0x00000000 | 306 | tied with wrap |
| 0x80000000 | 161 | |
| 0x20000000 | 92 | |
| 0x40000000 / 0x10000000 / 0xE0000000 / 0x90000000 | 24 / 11 / 9 / 4 | noise |
| 0xA0000000 / 0xC0000000 | 0 | |

Split of the 0x30000000 pointers: **860 into the code run**
([0x30010000, 0x30480000)) and **1,632 into the data run**
([0x304A0000, 0x30DA0000)) — i.e. the *whole* image, code and data, is
addressed at 0x30000000 + file offset. The pool values are dominated by the
0x30xxxxxx range (top-nibble histogram: 0x3… = 3,609 of the real-code pools,
vs 632 for 0x0…, 1,265 for 0x8…).

### 1.3 What the pointers are — and what they are not

- **They are data pointers.** The 1,632 data-run pointers are RAM objects:
  globals, task control blocks, tables (e.g. pools 0x30D43F8C/90/94/98/9C —
  consecutive entries of a RAM table; 0x3042C154, 0x3042C37C; the object
  0x30D42394 used for virtual dispatch, §4.3).
- **They are not (provably) code pointers.** The 860 code-run pointers do
  **not** resolve to function entries (only **4** pool values equal a known
  function entry under 0x30000000 — and also 4 under wrap, 0 under base 0,
  2 under 0x80000000; all noise-level). A Thumb-start test is also negative:
  only 21% of the 860 land on a plausible Thumb instruction start, vs 35%
  for random offsets in the code run — they point at *data embedded in the
  code run* (tables, pools), not at code. **So: the data is proven at
  0x30000000; the code's execution VA is not independently proven by the
  pools.** The most coherent model is a single image linked for 0x30000000
  (SDRAM) with the vectors remapped to 0xFFFF0000 (below) — but that last step
  is inference, labelled as such.
- **String pointers do not exist in the pools under any base.** For strings
  of length ≥ 8 (26,320 of them), pool values hitting a string start:
  0x30000000: 18; wrap: 40; base 0: 24; 0x80000000: 3. The wrap hits are
  all tiny values (0x8, 0x34, 0x43, …) coinciding with string offsets in the
  vectors block — noise. The 0x30000000 hits include real long strings
  (`nuance/tts/...`, `D:\work\T2020_120\...`) but only 18 of them. The four
  key strings are pool values under **no** base: `UpDate Conrol OPEN`
  (file 0x12038), `D:/system/update/t2020_firm.bin` (0x3D2FC),
  `step: update file %s` (0x1C4944), `eMMC UPDATE OK` (0x3CF1C). The USB
  descriptors (0xC640B0), the CBW table (0x1BFCF4) and the INQUIRY vendor
  string (0x1BA7C) are likewise pool values under **no** base. This is
  explained by §4, not by a wrong base.
- A naive whole-file word scan (the method behind DM5-B's "0 hits") was
  re-run with all 122,748 strings: wrap 603 / base-0 241 / 0x20000000 273 /
  0xE0000000 567 hits vs ~33 expected random — but these are **confounded
  by instruction encodings** (ARM instruction words 0xE… minus base
  0xE0000000 land in the string-dense low range; same for Thumb pairs under
  0x20000000). The pool-only test in §1.2 is the valid one; the whole-file
  scan is not evidence for any base.

### 1.4 So what is 0xFFFF0000 then?

The vectors. The vector table (file 0) is a table of ARM `BL`s, the CPU
fetches vectors from 0x00000000 or 0xFFFF0000, and the first-64KB block
contains the boot-time hardware-init handlers (§3.3). The wrap model
survives **only** as the vector mapping (MMU maps VA 0xFFFF0000 → the
vectors); it is **not** the execution base of the main image. DM5-B's
"CMP at VA 0x27d004 matches file offset 0x28d004" check is circular — it
assumes the wrap mapping to compute the VA, so it cannot confirm it.

---

## 2. DM5-B's "one genuine xref" is wrong

DM5-B's decisive evidence was: the string `UpDate Conrol OPEN` (file
0x12038) is referenced from VA 0x6910c inside `FUN_00068ffc`, as the literal
word `0x00002038` = wrap VA of file 0x12038, held in `DAT_000690f4`.
Ground truth from the Ghidra program (re-checked in my copy):

- The dword at VA 0x690f4 is **`0x2701`, not 0x2038** (verified against the
  raw file: part2 offset 0x690f4 = firmware file 0x790f4 = `01 27 00 00`).
  The byte pattern `38 20 00 00` occurs 37 times in the firmware — **none**
  at file 0x790f4.
- The instruction at 0x6910c is `ldr r0,[r1,#0x4]` — it loads from
  `r1+4`, where `r1 = r7 + 0x14` and `r7 = r5 + index*0x1c + 0x2020`.
  Ghidra's reference "from 0006910c type=DATA to 0x2038" is a
  **constant-propagation artefact**: it assumes the base register r5 = 0,
  giving 0x2020 + 0x18 = 0x2038. r5 is the function's first parameter (a
  control-block pointer), not 0. The reference is spurious.
- The coincidence that makes it look convincing: the pool offset 0x2020
  plus 0x18 happens to equal 0x2038, which happens to be the wrap VA of the
  string at file 0x12038. Two coincidences stacked on an artefact.
- The pool words in that function (0x690e4: 0x2160, 0x690e8: 0x2020,
  0x690ec: 0x8102, 0x690f0: 0x2278, 0x690f4: 0x2701, 0x690e0: 0xFFFF) are
  **structure offsets and numeric IDs relative to r5**, not absolute
  addresses (see §4.1). There is **no genuine string xref in the image**
  under any base tested — which is exactly Robbie's observation.

---

## 3. The MMU verdict: yes, there is one — and it is used for per-process address spaces

### 3.1 CP15 instructions found (41 total, all ARM, len 4)

| Address | Instruction | Meaning |
|---|---|---|
| 0x77640 / 0x7764C | `mrc/mcr p15,0,r0,c1,c0,2` | read-modify-write of an auxiliary control register + `mcr p15,0,r0,c7,c5,4` (flush prefetch buffer) |
| 0x77F5C–0x7812C | `mcr p15,0,rX,c7,c14/c5/c10/c6,…` | cache-maintenance block (clean/invalidate D-cache, invalidate I-cache, flush prefetch buffer) |
| **0x79A3C / 0x79A44** | `mrc p15,0,r0,c1,c0,0` then `mcr p15,0,r0,c1,c0,0` with `bic r0,r0,#0x1` | **read SCTLR, clear bit 0 = MMU DISABLE**, then TLB invalidate (`mcr p15,0,r0,c8,c7,0`), cache invalidate, and `ldr pc,[0x79a68]` where the pool word is **`0xA0000000`** — MMU off, then an absolute jump to 0xA0000000 |
| 0x7DD5C | `mrc p15,0,r0,c0,c0,0` | read MIDR (CPU ID) |
| **0xA191C / 0xA1928** | `mrc p15,0,r2,c2,c0,0` / `mcr p15,0,r1,c2,c0,0` | **read/write TTBR0** (inside the setter at 0xA1908) |
| 0xA192C | `mcr p15,0,r0,c13,c0,1` | write Context ID (ASID) |
| 0xA1934 | `mrc p15,0,r0,c2,c0,1` | read TTBR1 |
| 0xA189C | `mcr p15,0,r0,c13,c0,4` | write c13,c0,4 — **unidentified** (no such register on ARMv5/v6 as documented; possibly a core-specific op — see §3.2) |
| 0xA64A4 | `mrc p15,0,r0,c0,c0,1` | read cache type register |
| 0x20A2B4, 0x2FEDC8, 0x2FEDE8 | `mcr p15,0,rX,c7,c10/c14,…` | D-cache clean/invalidate by MVA |

### 3.2 The TTBR setter — the page table is runtime data

The setter at VA 0xA1908:
```
cmp r1,#0x0
mrceq p15,0x0,r1,cr2,cr0,0x1   ; if r1==0: r1 = TTBR1
moveq r0,#0x0
mov r2,#0x0
mcr p15,0x0,r2,cr7,cr10,0x4    ; clean D-cache line
mrc p15,0x0,r2,cr2,cr0,0x0     ; r2 = TTBR0
and r2,r2,#0x1f                ; keep TTBR0 attribute bits
orr r1,r1,r2
mcr p15,0x0,r1,cr2,cr0,0x0     ; TTBR0 = new base
mcr p15,0x0,r0,cr13,cr0,0x1    ; Context ID = r0 (ASID)
bx lr
```
Its three call sites (all in the 0x11Bxxx memory manager) pass the TTBR base
and ASID **from struct fields**, not constants: `ldr r0,[r5,#0x20];
ldr r1,[r5,#0x1c]; bl 0xA1908` (0x11B478),
`ldr r1,[r0,#0xdc]; ldr r0,[r0,#0xe0]; bl 0xA1908` (0x11B4A0),
`ldreq r1,[r4,#0xdc]!; ldreq r0,[r4,#0x4]; bleq 0xA1908` (0x11BFE8).
So each address space (process) carries its own page-table pointer
(+0x1C/+0xDC) and ASID (+0x20/+0xE0/+0x4). The MMU is used for
**per-process address spaces** (T-Kernel with memory protection), and the
page table is **built at runtime in RAM** — which is why no static page
table exists in the image: a scan of all 16 KB-aligned offsets for a
4096-entry section-descriptor table found only false positives
(0x678000 = 4,028 words of the fill constant `0x00020202`; 0xD90000 =
a bit-pattern test table). The exact VA→PA mapping therefore **cannot be
read statically**; it must come from a live device (or from the boot code
that builds the kernel table — see §8).

The MMU-disable sequence (0x79A2C) is called from a teardown path
(0x758E8, `blne 0x79a2c`, conditional on r4 ≠ 0, inside a function that
also calls the deinit routines at 0x7583C/0x9A3E8/0x77A8C) — i.e. the MMU
is switched off when the system is being torn down, and execution then
jumps to 0xA0000000 (a different region — most plausibly a bootloader /
next-stage entry, given DM5-B's reset-handler literals in the 0xA0000000
region: MMIO 0xA0000078, stack top 0xA001FFF0). Only one SCTLR write exists
in the disassembled code, and it *disables* the MMU — the boot-time
*enable* is in code not yet disassembled (the reset continuation, §8).

### 3.3 The vectors block is boot-time hardware init, chained through the vectors

All eight vector targets were force-disassembled (ARM). Each handler ends
with `bx lr`, and each vector is a `BL` to its handler — so the reset flow
**chains through the vector table**: reset → PLL init → next vector →
next init → … The handlers are hardware bring-up, all loading a peripheral
base from a literal pool and writing config values:

| Vector target | What it does | Base (pool) |
|---|---|---|
| 0xFFFF01E4 (reset) | PLL/clock init: writes 0x79 to [base+0x84], divider values, polls the lock bit (+0x80 & 0xF00 == 0x100), delay loop, returns | **0xC0110000** (file 0x57C) — correction to DM5-B: the 0x79 write is to **+0x84**, not +0x4 |
| 0xFFFF05F0 (undef) | controller init: writes config values to [base+0x200…0x338] | **0xC0140000** (file 0x864) |
| 0xFFFF08FC (FIQ) | address-window setup: writes 0xFE000000 to [+0x104], 0x20000000 to [+0x130], etc. | **0x2FFF0000** (file 0xAAC) |
| 0xFFFF0AD4 (reserved) | controller init with status polling (+0x20 bit 0x2, +0x10 bits 0x300) | **0xC00A2000** (file 0xB94), second base **0xC00A1000** (file 0xBAC) |
| 0xFFFF02B8 / 0xFFFF038C / 0xFFFF03A4 / 0xFFFF0700 | further init subroutines (32–64 addrs each) | same 0xC0110000 block |

No handler touches TTBR/SCTLR — the MMU setup is later in the boot flow
(not yet disassembled).

---

## 4. How strings and tables ARE referenced

### 4.1 Base register + literal-pool offsets (proven)

The update-control function at VA 0x68FFC (Thumb; see §5) works on a
control block passed in r0 → r5. Every access is `r5 + constant`, with the
constants coming from literal pools:

```
ldr r0,[0x690e4]  ; 0x2160
ldr r1,[0x690f0]  ; 0x2278
add r3,r5,r0 / add r6,r5,r1 / add r4,r5,r1
ldr r3,[0x690e8]  ; 0x2020
add r7,r1,r3       ; r7 = r5 + index*0x1c + 0x2020
```
The pool values 0x2160, 0x2020, 0x2278, 0x8102 are **field offsets into a
large control object**, not addresses. The same pattern is everywhere:
`ldr rX,[rY,#imm]` with rY a struct pointer, and `ldr rX,[pool]` loading
a RAM object address (0x30xxxxxx) that is then dereferenced. This is why
absolute-address word scans find nothing: the addresses that matter are
RAM object addresses, and the strings are reached *through* objects.

### 4.2 Numeric message IDs via a T-Kernel mailbox (proven — the log function)

The function at VA 0x68CE8 (Thumb), called by the update-control function,
was disassembled via a scratch block. It is **not** a log function that
takes a string — it builds a **mailbox message** on the stack and posts it:

```
push {r4,lr}
ldr r4,[0x690e0]      ; 0xFFFF
sub sp,#0x30
strh r4,[sp,#0x24]    ; [msg+0x20] = 0xFFFF
str r1,[sp,#0x28]     ; [msg+0x24] = arg2 = 0x2701
str r2,[sp,#0x2c]     ; [msg+0x28] = arg3 = 0x370 / 0x389
str r4,[sp,#0x8]      ; 0xFFFF
str r1,[sp,#0x4] = 0x20 ; ... [msg+0x0]=0x20, +0x8=1, +0xC=1, +0x10=0, +0x18=3
ldr r0,[r0,#0x0]      ; pointer from the control block (mailbox handle?)
str r0,[sp,#0x20]
add r0,sp,#0x4
bl 0x001f1a3a          ; mailbox send
mov r0,#0x0
pop {r4,pc}
```
Both call sites pass **arg2 = 0x2701 constant** (first site loads it from
pool 0x690F4; second site loads it from pool 0x6952C — the same value
0x2701); arg3 differs (0x370 vs 0x389 — plausibly a line number or a
state/status value; not decided statically). So the string
`UpDate Conrol OPEN` is rendered by the **receiving task**, which looks up
message ID 0x2701 in its own table. No code anywhere needs the string's
address — which is exactly why 13 of DM5-B's 14 strings have zero xrefs.
The same mechanism almost certainly serves the other console/log strings
(the `up open` / `up close` / `up log` command strings at file
0x11ED4–0x12038 sit next to the ID-driven control block).

### 4.3 RAM vtables (proven)

Immediately after the MMU-disable function, two small functions do
C++-style virtual dispatch through a RAM object:
```
ldr r0,[0x79a8c]   ; 0x30D42394 (a global RAM object)
ldr r0,[r0,#0x0]
ldr r1,[r0,#0x1c]  ; vtable slot +0x1c (second fn: +0x20)
blx r1
```
Function pointers live in RAM objects and are loaded via RAM — never as
literal-pool constants. Any dispatch that goes through a RAM vtable or a
T-Kernel task table is invisible to static call-graph and xref searches.
This is a second, independent reason the SCSI dispatch resists static
location (§6).

---

## 5. The code is mostly Thumb, and most of it is outside any function

DM5-B reported "7,619 functions, all ARM, 0 Thumb". That is wrong on both
counts:

- **Instruction census** (whole program, Ghidra listing): 2,354,207
  two-byte (Thumb) instructions vs 408,205 four-byte (ARM or Thumb-BL).
  The application code is predominantly Thumb; the boot/vector code and
  the T-Kernel CPU layer (0xA1800 context-switch/MMU code, 0x79A2C
  MMU-disable) are ARM. Sampled TMode context: Thumb at 0x68FFC and
  0x200000, ARM at 0x10000, 0x100000 and 0xFFFF01E4 — the mode varies by
  region, as in a normal mixed ARM/Thumb firmware. (Caveat: the raw counts
  include regions of the second data run that auto-analysis mis-decoded as
  code, so the absolute numbers overstate the total; the *proportion* in
  the real code regions and the sampled TMode values are the reliable part.
  DM5-B's FuncMap counted Thumb only by `(entry & 1) == 1` over registered
  functions — see next point.)
- **Function coverage:** 608,527 instructions are inside functions vs
  **2,153,885 outside any function (78%)**. The update-control function at
  0x68FFC itself has **no Function object** (`getFunctionContaining`
  returns null) — it is disassembled code that was never wrapped in a
  function, reached via a table rather than a call (it has zero callers,
  §6). Any analysis that walks functions (DM5-B's FuncMap, call graphs,
  decompiler-driven searches) sees only a minority of the code. The
  dispatch hunt in §6 was therefore run on the *instruction listing*,
  not on functions.

---

## 6. SCSI dispatch re-hunt (with the corrected model)

### 6.1 What was searched

| Search | Result |
|---|---|
| Jump-table `LDR` with shifted index (`ldr rX,[base,idx,lsl #2]`) | **1,708 hits** — but all are *data-table loads*, none a jump. Clusters at 0x7542C–0x75794, 0x7A3A4–0x7A3CC, 0x7C944–0x7C958, 0x88D70–0x88DF8. No base/index pair is attributable to a CDB opcode (the index sources were not traced to a CDB byte; the tables' bases are RAM/struct pointers). |
| Table jump `ldr pc,[base,index,lsl #2]` | **0 hits.** The only indirect jump in the listing is `ldr pc,[r12,#0x0]` at 0x7A758 (a vtable-style jump through a register, not an indexed table). 215 `ldr pc,[sp],#0x4` are plain returns; 242 `mov pc,…` are returns/mode switches. |
| CBW constant `0x43425355` ("USBC") as a pool value | **0 genuine hits.** The only two pool occurrences are referenced by `strh` instructions at 0x811956/0x841A88 — inside the mis-decoded second data region (artefacts). The CBW table itself (file 0x1BFCF4, `USBCUSBS`) is a pool value under **no** base (§1.3). A CBW check, if present, is byte-wise or goes through a base+offset table — or lives in code that was never disassembled. |
| USB descriptors / INQUIRY vendor as pool values | **Not present under any base** (§1.3). |
| Callers of the update-control function (0x68FFC) | **None.** It is reached via a table, not a call. |
| Callers of the log function (0x68CE8) | Two, both in 0x68FFC (§4.2). |

### 6.2 Verdict: dispatch still not found — now with the mechanism understood

The dispatch was not located. The corrected model explains *why* static
methods keep failing, with evidence for each point:

1. **The code that matters is largely outside functions** (§5) — call-graph
   and decompiler searches never see it.
2. **Dispatch goes through RAM vtables and task tables** (§4.3, §6.1) —
   the handler address is loaded from a RAM object at runtime, so no
   static reference to it exists.
3. **Tables are reached by base register + offset** (§4.1), not by absolute
   address — so table bases never appear in literal pools.
4. **Strings/commands are keyed by numeric ID** (§4.2) — the "command" is
   an ID in a mailbox message, not a string or a CDB constant in code.
5. The USB/MSC task entry itself is reached via a T-Kernel task table
   (never disassembled, because no call leads to it).

This is a documented negative, not a failure to look: the searches above
cover the whole disassembled listing. The dispatch will almost certainly
only be found by (a) a live USB trace, or (b) disassembling the USB task
region once it is identified — see §8.

---

## 7. Corrections to DM5-B (explicit)

1. **Load base 0xFFFF0000-wrap: withdrawn.** Its only evidence, the
   "one genuine xref" (0x2038), is a Ghidra constant-propagation artefact
   plus a coincidence (§2). The evidence now favours **0x30000000 (SDRAM)**
   for the image's data (2,540 vs 306 genuine pointers, §1.2); the vectors
   live at 0xFFFF0000 via the MMU. The code's execution VA is **not**
   independently proven — see §1.3.
2. **"7,619 functions, all ARM, 0 Thumb": wrong.** The code is
   predominantly Thumb, and 78% of disassembled instructions are outside
   any function (§5).
3. **Reset-handler literal:** the PLL init writes 0x79 to
   **[0xC0110000+0x84]**, not +0x4 (§3.3). The base 0xC0110000 is correct.
4. **"CMP at VA 0x27d004 matches file offset 0x28d004": circular**, not
   independent evidence (§1.4).
5. **Unchanged:** the TrgtCtrl* correction (display functions, not
   update), the update-engine string sequence and file offsets, the
   DssDecryptFileProc validation findings, the USB descriptor decode
   (VID 0x07B4, PID 0x0241 in the descriptor), the INQUIRY vendor string,
   and the CBW/CSW signature table — file offsets are base-independent,
   so none of those move. Only their *VAs* change: under 0x30000000, VA =
   0x30000000 + file offset (e.g. update path `D:/system/update/
   t2020_firm.bin` at file 0x3D2FC → VA 0x3003D2FC; update-engine strings
   at file 0x1C4854–0x1C4EEA → VA 0x301C4854–0x301C4EEA).

---

## 8. What this changes, and the next probes

**For the replacement updater: nothing on the host side.** DM5-A's exact
CDBs (E4 00 then E4 03), their order, the 300 s timeout, the admin gate,
and DM5-B's §8.3 preconditions (file in place, byte-identical `.bin`,
mass-storage mode) are all unaffected by the device-side addressing
correction — they describe what the host sends, not where the device's
code lives. What changes is the *device-side* picture: the dispatch will
not be found by more static searching of the same kind, and any future
static work must start from the corrected model (Thumb code, base
0x30000000 for data, RAM vtables, ID-keyed messages, functions missing
from the map).

**Next probes, in order of decisiveness:**

1. **Live USB trace (DM5-B Q1, still the decisive probe).** Put the
   recorder in mass-storage mode, capture USB traffic (usbmon/Wireshark)
   while the genuine updater — or `sg_raw` — sends E4 00 and E4 03, and
   record the CSW status and the 256-byte E4 00 payload. This gives the
   ground truth for the payload layout and whether E4 03 completes
   synchronously, without needing the dispatch address at all.
2. **Find the USB/MSC task region.** Candidates: the code touching the
   USB controller MMIO (the 0xC0050000 block appears in pools near the
   MMU-disable code; the descriptor table at file 0xC640B0 and the CBW
   table at 0x1BFCF4 must be reached from somewhere — trace the
   base-register chain backwards from a function that uses a nearby
   string, §4.1-style). Once the region is identified, force-disassemble
   it in the correct mode (Thumb vs ARM per the TMode context — note the
   TMode-setValue pitfall in §9) and look for the CBW byte-compare and
   the E4 branch.
3. **Disassemble the boot flow past the vector handlers.** The reset
   chain (§3.3) ends at the FIQ handler; find where the image is copied
   to 0x30000000, where the kernel page table is built, and where the MMU
   is enabled (the only SCTLR write found *disables* it). That flow pins
   the code's execution VA and the kernel VA→PA mapping.
4. **The log-task string table.** Find how message ID 0x2701 maps to
   `UpDate Conrol OPEN` in the receiving task. That validates the
   ID mechanism (§4.2) and may reveal the command-table structure the
   SCSI dispatch uses (a numeric-ID dispatch would look exactly like
   this).

---

## 9. Work log (methods, pitfalls, files)

- **Project:** copied `~/workspace/agent-trees/run-DM5-B/ghidra_proj/` to
  `~/workspace/agent-trees/run-DM5-D/ghidra_proj/` (480 MB); all Ghidra
  work in the copy; the original was not written to. Ghidra 12.2, JDK 25,
  `GHIDRA_HEADLESS_MAXMEM=4G`, `-noanalysis -process part2_main.bin
  -postScript <script>` (project opens in ~45–120 s per run).
- **Scripts** (`run-DM5-D/ghidra_scripts/`, copies in the Ghidra install's
  `Ghidra/Features/Base/ghidra_scripts/`): `CheckXref.java` (ground truth
  on the 0x2038 claim), `Dm5dSurvey.java` (mode census, pool census,
  CP15 scan), `Dm5dStage2.java` (pool census via references, CP15 detail,
  force-disassembly attempts), `Dm5dStage3.java` (callers of the MMU/TTBR/
  log functions), `Dm5dStage4.java` (vector targets), `Dm5dStage5.java`
  (function entries, jump-table scan, scratch block), `Dm5dStage6/7/8.java`
  (log-function scratch attempts). DM5-B's scripts were reused where
  applicable (`ProbeXrefs`, `ForceDisasm`, `FuncMap`, `FindCmp`,
  `FindImm`).
- **Pitfalls recorded (so the next agent doesn't repeat them):**
  - `SymbolTable.getSymbols()` takes an address argument; the no-arg
    call does not compile. Use `getSymbols(Address)` or iterate references.
  - `ProgramContext.setValue` for TMode: the TMode register's bit is
    **bit 63** (mask `0x8000000000000000`), not bit 0 — passing
    `BigInteger.ONE` sets the wrong bit, and read-back shows 0. Setting
    TMode over a range containing instructions with a different context
    throws `ContextChangeException`. The working method for
    force-disassembling Thumb code was **seeding the disassembler with the
    address's T-bit set** (0x68ce9): the disassembler takes the mode from
    the seed LSB, no context change needed.
  - `Memory.createUninitializedBlock` + `setBytes` fails
    (`MemoryAccessException`); use `createInitializedBlock` with a
    `ByteArrayInputStream` — and remove a stale block of the same name
    first (`MemoryConflictException`).
  - Whole-file word scans for a base are confounded by instruction
    encodings (ARM words 0xE… minus base 0xE0000000, Thumb pairs under
    0x20000000). Only pool words actually loaded by code are valid
    evidence for a base.
  - `Disassembler.disassemble()` can return `+0 addrs` while still having
    disassembled the region — check the listing, not the count.
- **Outputs** (`~/workspace/agent-trees/run-DM5-D/`): `check_xref.txt`,
  `mode_census.txt`, `cp15.txt`, `cp15_detail.txt`, `cp15_ranges.txt`,
  `pool_census.txt`, `pool_refs.txt`, `callers.txt`, `dis_68ce8.txt`,
  `dis_reset.txt`, `dis_vectors.txt`, `dis_mmudisable.txt`,
  `dis_logfn.txt`, `dis_logfn_scratch.txt`, `dis_68ce8b/c.txt`,
  `dis_resetb/c.txt`, `func_entries.txt`, `funcmap.txt` (reused),
  `jumptable.txt`, `force_stage*.txt`, `*_run.log`.
- **Firmware:** `~/workspace/agent-trees/run-DM5-A/extracted/st1_firmware.bin`
  (14,242,828 bytes, SHA-256 `1a47a53e…410e9`, unchanged).
- **Companions:** `~/workspace/agent-trees/REPORT-DM5-A.md` (host side),
  `~/workspace/agent-trees/REPORT-DM5-B.md` (device side, partially
  corrected here).
