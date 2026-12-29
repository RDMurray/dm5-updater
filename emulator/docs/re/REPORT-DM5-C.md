# REPORT-DM5-C — How the DM5 verifies an image (DSS crypto, header checks, update engine)

Agent DM5-C, 2026-11-26. Answers Robbie's question: *"how can it verify exact image? Is it signed or something? there are certainly different fw versions."*

**Short answer: the firmware `.bin` is NOT verified by a digital signature, and NOT by the `DssDecryptFileProc` crypto that DM5-B attributed to it. The DSS crypto (AES, password-derived key) is for DSS *audio* files (`.dss` / `.ds2` / `.enc`), not for the firmware. The shipped `t2020_firm.bin` is a raw, plaintext ARM image — it would FAIL every DSS header check. The update engine copies the `.bin` onto the eMMC filesystem as an ordinary file with NO validation in the copy step, and triggers programming via a mailbox message whose receiving task was not located in this pass. No firmware-version check, signature check, or checksum on the `.bin` was found in the code examined. That is a finding about the code examined, not a proof that no check exists anywhere — §7 lists the exact unexamined places.**

All addresses below are given as **part2 VA** (Ghidra program `part2_main.bin`, base 0) and as **file offset in `st1_firmware.bin`** (file offset = part2 VA + `0x10000`, because the first 64 KiB of the image is the vector table, `part1_vectors.bin`). The load base question (0xFFFF0000 vs something else) is DM5-D's; nothing in this report depends on it except where noted. Every function cited was disassembled from Thumb assembly (recursive-descent Capstone + Ghidra listings), because the Ghidra decompiler fails on the Thumb functions in this image (see §8). Every statement marked **[inference]** is a conclusion drawn from the assembly, not a directly observed fact.

---

## 1. Direct answer to Robbie's question

### 1.1 Is the firmware image signed?

**No evidence of a digital signature on the firmware image was found.** There is:

- **No asymmetric crypto anywhere in the verification path examined.** No RSA/ECC code, no public-key constant, no signature field in the `.bin`. The only crypto in the image is symmetric AES used for DSS audio files (§2).
- **No checksum/CRC field in the `.bin`.** The file is 14,242,828 bytes; it ends with 64+ zero bytes (no trailing CRC/signature), and its size is **not** a multiple of 512 (`14,242,828 mod 512 = 12`). A CRC32 of the file body does not match any trailing word (checked: last 4/8/16 bytes are all zero; `crc32(whole file) = 0x4a9e74a0` with no matching stored value found).
- **No firmware-version check was found in the update engine.** The version that *is* checked (§3) is a DSS *file-format* version (0/1/2), not the firmware version "1.300".

**[inference]** The device appears to trust the file the host updater places at `D:/system/update/t2020_firm.bin` once the E4 03 command arrives. The E4 03 command itself is the authorisation — the host has already copied the file, and the device proceeds. This is consistent with the host-side updater (DM5-A) doing no signing either: it copies a plain `.bin` and sends E4 00 then E4 03.

**Caveat (important):** the actual programming step is dispatched through a T-Kernel mailbox (function `0x2806c`, §5.3), and the receiving task's code was NOT located in this pass. A checksum/signature check could live in that task, or in the bootloader that consumes `t2020_firm.bin` at the next boot. §7 gives the precise next probes. Do not treat "no check found" as "no check exists".

### 1.2 "There are certainly different fw versions" — would the device accept another genuine Olympus version?

**The DSS version check does not gate firmware versions at all** — it gates DSS audio file formats, and the `.bin` is not a DSS file (§4). So the DSS version rule (exact-match 0/1 for `.dss`, exactly 2 for `.ds2`) says nothing about whether the device would accept firmware 1.20 or 1.40.

**No firmware-version comparison was found in the update engine code examined** (the file-copy function `0x1b46bc` and the eMMC Boot orchestrator `0x1b4b42` contain no version field read, no version constant, and no version comparison). **[inference]** If the only gate is the E4 03 command plus a byte-identical file layout, a different genuine Olympus `.bin` (same layout, different version string) would most likely be accepted and installed, because nothing in the examined path reads the version. This is an inference from absence in the examined code, and the unexamined mailbox task / bootloader (§7) is exactly where such a check would hide. The "Ver 1.300" string exists in three places in the image (file `0x492bc`, `0x696f0`, `0x1c2d28`) but none of them is read by the update engine.

### 1.3 What "verify exact image" actually means on this device

There are two different "verifications" in the firmware, and DM5-B conflated them:

| Mechanism | Applies to | What it verifies | Where |
|---|---|---|---|
| **DSS file validation + AES decrypt + 4-byte Verify** | DSS audio files (`.dss`, `.ds2`, `.enc`) | File-format version, self-id, size, password (via a 4-byte check value) | `DssDecryptFileProc` VA `0xc20a` (file `0x1c20a`) + `DssCrypt*` at VA `0xef20`–`0xf018` |
| **Firmware update** | `t2020_firm.bin` (raw ARM image) | **Nothing found in the examined code** — copied as a file, no header/version/signature check | Update engine VA `0x1b46bc` / `0x1b4b42` (file `0x1c46bc` / `0x1c4b42`) |

The "Verify" in `DssDecryptFileProc` is a **symmetric password check** (a 4-byte comparison), not a digital signature and not an image-integrity check. See §2.4.

---

## 2. The DSS verification mechanism (audio files) — fully disassembled

This section answers the "how does it verify" question for the mechanism that *does* exist in the image. It is the DSS audio-file crypto. It does **not** apply to the firmware `.bin` (§4), but it is the only verification machinery in the firmware, so it is documented in full.

### 2.1 The two Proc functions (entry points)

| Function | VA (part2) | File offset | Size | Role |
|---|---|---|---|---|
| `DssEncryptFileProc` | `0xbad2` | `0x1bad2` | 463 instructions, 56 calls | Encrypt a `.dss`/`.ds2` file → `.ds2` (encrypted) |
| `DssDecryptFileProc` | `0xc20a` | `0x1c20a` | 401 instructions, 53 calls | Decrypt an encrypted file → plaintext |
| Byte-swap helper | `0xbab8` | `0x1bab8` | 13 instructions, 0 calls | Swap adjacent byte pairs (endianness) |
| `DssCryptGenerateSalt` | `0xef20` | `0x1ef20` | 28 instructions | Derive a 16-byte salt from the password |
| `DssCryptInitEncrypt` (encrypt side) | `0xef60` | `0x1ef60` | 33 instructions | Derive the AES key schedule from password+salt |
| `DssCryptInitEncrypt` (decrypt side) | `0xefaa` | `0x1efaa` | 33 instructions | Same, via a different KDF entry (`0x120a6` vs `0x12054`) |
| `DssCryptEncrypt` | `0xeff4` | `0x1eff4` | 16 instructions | AES-encrypt a 496-byte payload |
| `DssCryptDecrypt` | `0xf018` | `0x1f018` | 16 instructions | AES-decrypt a 496-byte payload |
| KDF (encrypt) | `0x12054` | `0x22054` | 39 instructions | Password+salt → AES key (calls hash `0x1aeee` + AES key expansion `0x18448`) |
| KDF (decrypt) | `0x120a6` | `0x220a6` | 39 instructions | Same, via `0x120a6` (mirror of `0x12054`) |
| Hash / key-mix | `0x1aeee` | `0x2aeee` | 69 instructions | XOR two 16-byte inputs, AES-encrypt the result → 16-byte key + 4-byte check |
| AES core (key expansion + block cipher) | `0x18448` | `0x28448` | 1,479 instructions | AES-128/192/256, T-table implementation |
| AES stream core (encrypt) | `0x120f8` | `0x220f8` | 52 instructions | Byte-wise AES-CTR-like loop over the payload |
| AES stream core (decrypt) | `0x12164` | `0x22164` | 52 instructions | Mirror of `0x120f8` |
| `memcpy` (ARM) | `0x1388d0` | `0x2388d0` | — | Plain ARM `memcpy` (called via BLX); copies the 300-byte AES context |

Both Proc functions were disassembled end-to-end (recursive descent, `run-DM5-C/dis_encrypt.txt` and `dis_decrypt.txt`). The crypto functions were disassembled the same way (`dis_crypt_*.txt`, `dis_crypt2_*.txt`, `dis_aes.txt`, `dis_hash.txt`).

### 2.2 Header checks — field offsets and acceptance rules

Both Proc functions read the first 512-byte block of the input file into a malloc'd buffer and check the same header fields. Offsets are **from the start of the file** (buffer offset = file offset for the first block).

| Field | File offset | Size | Check (Encrypt) | Check (Decrypt) |
|---|---|---|---|---|
| **Header block num** | byte **0** | 1 byte | Must be **!= 0**, else "Invalid header block num." | Same |
| **Self id** | bytes **1–3** | 3 bytes | `memcmp` against a 3-byte expected value from RAM (see §2.3), else "Invalid self id." | Same (different RAM address) |
| **Version id** | bytes **4–5** | LE u16 | See §3 (exact-match by file type) | Must be **exactly 2** |
| **(field at offset 6)** | bytes **6–7** | LE u16 | Rewritten to **3** on output (Encrypt); rewritten to **3** on output (Decrypt) | Same |
| **Salt** | bytes **326–347** (`0x146`–`0x15b`) | 22 bytes | Written at finalise (see §2.5) | Read at start (copied to stack at `sp+4`) |
| **Infile size** | — | — | Size must be a **multiple of 512** (`size & 0x1FF == 0`), else "Invalid infile size." | Same |

Additional pre-header checks (both): the input path must be ≥5 chars, the char at `[len-4]` must be `'.'`, and the 3-char extension must match (Encrypt infile: `"dss"` or `"ds2"`; Encrypt outfile: `"ds2"`; Decrypt infile and outfile: the 3-byte value at RAM `0x3001ac18` — see §2.3). The header-block loop then copies the remaining header blocks verbatim: the loop runs while the block counter `r5 < r7`, where `r7` = byte 0 (the header block num), so **byte 0 is the count of 512-byte header blocks** (the first block plus `r7-1` more).

**The header-block-num, version-id and self-id checks are all exact-match / non-zero tests — there is no range, no minimum, and no "newer is OK" rule.** See §3 for the version rule in detail.

### 2.3 Self id — what it is, and the unresolved exact bytes

"Self id" is a **3-byte file-type tag** at file offset 1, compared with `memcmp` (3 bytes) against an expected value that lives in **RAM** (a `.data` address), not in the image as an ADR-reachable string. The RAM addresses are read from the Proc functions' literal pools:

| Use | RAM address | Source pool |
|---|---|---|
| Encrypt, `.dss` input self-id | `0x3001ac14` | pool at VA `0xbea8` |
| Encrypt, `.ds2` input self-id | `0x3001ac18` | pool at VA `0xc070` |
| Decrypt, infile/outfile extension (3 bytes) | `0x3001ac18` | pool at VA `0xc328` |
| Decrypt, input self-id expected | `0x3001b0b0` | pool at VA `0xc584` |
| Decrypt, output self-id (written) | `0x3001ac18` | pool at VA `0xc808` |

The `.data` initial values for these RAM addresses were **not recovered** — the ROM→RAM `.data` copy routine was not located, and the expected 3-byte values do not appear as duplicates in the image (the only occurrences of the relevant strings are the ADR-referenced ones in the Proc code itself). Two hypotheses remain, **unresolved**:

- **H1 — `0x3001ac18` = `"enc"`:** favoured by the Encrypt-write evidence. Encrypt writes the 3 bytes `"enc"` (from the image string at VA `0xc0b0`) as the self-id of its `.ds2` output. If the expected `.ds2` self-id were `"enc"`, then Encrypt's output would pass its own input check — a self-consistent round-trip. Under H1, Decrypt works on `.enc` files (which is consistent with the DSS file type being called `.enc` in the console help).
- **H2 — `0x3001ac18` = `"ds2"`:** favoured by the extension naming (the file type is `.ds2`). Under H2, Encrypt's output (self-id `"enc"`) would fail Encrypt's own `.ds2` input check — possible if Encrypt is one-way (`.dss` → `.ds2`) and the `.ds2` input path is for recorder-produced files whose self-id is `"ds2"`, not for Encrypt's own output.

**Do not assert either value.** The self-id exact bytes are unresolved; the next probe is to find the ROM→RAM `.data` copy (the literal-pool word `0x30010000` occurs at file offsets `0x4e89e`, `0x6953e`, `0xa75778`, `0xb7bcc6` — these are leads) or to observe the values live.

**[inference]** "Self id" is a file-type/format tag (which DSS variant produced the file), not a device model, serial number, or region code. It distinguishes `.dss` from `.ds2`/`.enc` files. It does not encode the recorder model.

### 2.4 The crypto — AES, password-derived key, 4-byte Verify (not a signature)

**Algorithm: AES.** The evidence is conclusive:

- `0x18448` (1,479 instructions) is the AES key-expansion + block cipher. It validates the key length as 4, 6, or 8 words (16, 24, or 32 bytes → AES-128/192/256), loads key bytes as big-endian words, and performs the round operations via **T-table lookups** (a table indexed by a byte value scaled by 4, XOR'd into the state — the standard fast-AES construction). This is why a raw AES S-box byte search of the image finds nothing: the S-box is folded into the T-tables, not stored as a standalone table.
- `0x120f8` / `0x12164` (the stream cores) process the payload byte-by-byte in 16-byte blocks, indexing a round-key table at `ctx+0x20` with 16-byte entries (`ctx[0x120]` is the round index, `ctx[0x128]` a block counter) — the AES block size.
- The cipher context is **300 bytes** (`0x12c`): a 32-byte header/state plus a round-key table at `ctx+0x20` (up to 256 bytes = 16 round keys × 16 bytes), the round index at `ctx+0x120`, and a counter at `ctx+0x128`.
- `0x1388d0` is plain ARM `memcpy` (confirmed by ARM disassembly — a word-copy loop with `ldm`/`stm`), not a crypto init. It copies the 300-byte AES context between a global and the stack.

**Key derivation (password → AES key):**

1. The password must be **4–16 characters** (checked by `strlen` in `DssCryptGenerateSalt` `0xef20`, in both `DssCryptInitEncrypt` functions, and in the KDF). Outside 4–16, the function returns failure (0 / −100).
2. `DssCryptGenerateSalt(password, salt_out)` (`0xef20`): validates the password length, then derives a **16-byte salt** (via helpers `0x1229a` / `0x122ce` / `0x1232a`).
3. `DssCryptInitEncrypt(password, salt, ctx)` (`0xef60` encrypt side, `0xefaa` decrypt side — identical except the KDF entry: `0x12054` vs `0x120a6`, which are mirror functions): calls the KDF `0x12054`/`0x120a6` with (password, password length, salt, ctx), which in turn calls the hash/mix `0x1aeee` and the AES key expansion `0x18448` to build the 300-byte AES key schedule, then `memcpy`s it to a global context.
4. The hash/mix `0x1aeee`: copies two 16-byte inputs to stack buffers, **XORs them byte-by-byte** into a 16-byte buffer, **AES-encrypts that single block** (via `0x1b8c4`), and outputs a 16-byte derived key plus a **4-byte check value**. This is a **custom KDF built on AES** (XOR + AES block), not a standard KDF (no PBKDF2/SHA/MD5 — and no SHA-256/MD5 constants exist in the image, consistent with the earlier negative search).

**Key size [inference]:** the KDF outputs a 16-byte key, so the DSS crypto is almost certainly **AES-128**. The `0x18448` routine supports 128/192/256-bit keys, but the 16-byte KDF output points to AES-128. This is an inference, not a directly observed key length.

**Where the key lives:** the key is **derived at runtime from the password + salt**; it is not stored in the image and not in the `.bin` header. The salt is stored in the file (22 bytes at offset 326). The password is supplied by the caller (the `DssDecryptFile` / `DssEncryptFile` wrapper APIs take a password; the console `dss decrypt in_path out_path [passwd|mode]` command takes it on the command line). There is **no public key and no stored expected hash** in the image for the DSS path.

**The Verify step (Decrypt only):** after `DssCryptInitEncrypt`, Decrypt does `memcmp(sp, sp+0x16, 4)` — it compares the **first 4 bytes of the derived context** (at `sp`) with **4 bytes at `sp+0x16`** (bytes 18–21 of the 22-byte salt block, which was copied from the file header at offset 326). If they differ, it logs "Verify failed." and aborts. **[inference]** This is a **password check**: the 4 bytes at `sp+0x16` are a stored check value (produced by the KDF's 4-byte output, §2.4 step 4) that only matches if the correct password was supplied, because the derived context depends on the password. It verifies **that the caller knows the password**, not that the file is a genuine Olympus image and not that the file contents are intact. It is a symmetric-key password check, not a digital signature and not an integrity MAC over the file.

**What the cipher operates on (per 512-byte data block):** the cipher is applied to **496 bytes starting at buffer+6** (`buffer+6`, length 496 = 512 − 16), not the whole block. The first 6 bytes of each block are not passed to the cipher. Before and after the cipher, the helper `0xbab8` is called on the same 496 bytes — it **swaps adjacent byte pairs** (a 16-bit endianness swap), i.e. it converts between little-endian and big-endian 16-bit words. **[inference]** The byte-swap is an endianness conversion for the DSS audio payload (the cipher/audio data is big-endian-oriented), not encryption. So the per-block transform is: byte-swap → AES → byte-swap.

**Data flow (Decrypt, per block):** `dss_fread` 512-byte block → byte-swap(`buffer+6`, 496) → `DssCryptInitEncrypt(password, salt+2, ctx)` → **Verify** (`memcmp` 4 bytes) → `DssCryptDecrypt(buffer+6, 496)` → byte-swap(`buffer+6`, 496) → `dss_fwrite` 512-byte block. (The InitEncrypt + Verify run once per block in the observed code — the Init is inside the loop.)

**Data flow (Encrypt, per block):** same, with `DssCryptGenerateSalt` once at the start, `DssCryptInitEncrypt` then `DssCryptEncrypt` per block, and a finalise step that seeks the output file to offset `0x146` (326) and writes the 22-byte salt there.

### 2.5 The salt (22 bytes at file offset 326)

- Encrypt: `DssCryptGenerateSalt(password, sp+2)` produces a 16-byte salt (stored at `sp+2`); a halfword at `[sp]` is set to 1; at finalise the function seeks the output file to offset `0x146` (326) and writes **22 bytes from `sp`** (the halfword + the salt + 4 more bytes — the 22-byte block includes the KDF's 4-byte check value at `sp+0x16`, which is what Decrypt's Verify compares against).
- Decrypt: copies the 22-byte salt from the file header (offset 326) to the stack at `sp+4`, then passes `sp+6` (the salt, skipping 2 bytes) to `DssCryptInitEncrypt`. At finalise it **erases the salt area in the output file to `0xFF`** (fills `sp+4` with `0xFF` for 22 bytes, seeks to `0x146`, writes 22 bytes) — i.e. the decrypted output file has its salt area blanked to `0xFF`.

---

## 3. The version-id check — exact-match, file-format version, NOT firmware version

This is the part of Robbie's question about "different fw versions". The answer is precise and comes directly from the disassembly.

**DssEncryptFileProc, version check (VA `0xbd5e`–`0xbd8e` region):**

```
ldrh r0, [buffer, #4]          ; version id, LE u16 at file offset 4
; if input type == 1 (.dss):
cmp  r0, #1 ; beq pass
cmp  r0, #0 ; beq pass
; else fail "Invalid version id."
; if input type == 2 (.ds2):
cmp  r0, #2 ; beq pass
; else fail "Invalid version id."
```

- For a `.dss` input, the version id must be **0 or 1**.
- For a `.ds2` input, the version id must be **2**.
- There are **two** "Invalid version id." references in Encrypt (ADR hits at VA `0xbd6e` and `0xbd88`) — one for each type branch. This is an **exact-match against a small set**, not a minimum, not a range, not "≥ some version".

**DssDecryptFileProc, version check:** the halfword at buffer offset 4 must be **exactly 2** (`ldrh r0,[r4,#4]; cmp #2; beq pass`, else "Invalid version id."). No type dispatch — Decrypt only accepts the encrypted format, version 2.

**What "version id" is:** a **DSS file-format version** (0/1 = unencrypted DSS format revisions, 2 = the encrypted `.ds2`/`.enc` format). It is **not** the firmware version. The firmware version string is "Ver 1.300" (file `0x492bc`, `0x696f0`, `0x1c2d28`); the version id is a 2-byte field in a DSS audio file header. They are unrelated quantities.

**Consequence for Robbie's "different fw versions" point:** the DSS version check cannot reject a different firmware version, because the firmware `.bin` is not a DSS file and never passes through this check (§4). Whether a different firmware version would be accepted is determined by the update engine (§5), which — in the code examined — contains no version comparison at all.

---

## 4. Reconciling the plaintext puzzle — the `.bin` is NOT a DSS file (correction to DM5-B)

**DM5-B's statement that "the `.bin` is validated BEFORE any write by `DssDecryptFileProc`" is wrong.** The `.bin` is not a DSS file, and `DssDecryptFileProc` would reject it at the first checks. The evidence (all re-verified by direct read of `st1_firmware.bin` in this pass):

| DSS requirement | `.bin` actual value | Result |
|---|---|---|
| Size must be a multiple of 512 | `14,242,828` bytes; `14,242,828 mod 512 = 12` | **FAIL** ("Invalid infile size.") |
| Version id (offset 4, LE u16) must be exactly 2 (Decrypt) | `377` (`0x0179`) | **FAIL** ("Invalid version id.") |
| Self id (offset 1, 3 bytes) must match the RAM expected value | `00 00 eb` | **FAIL** (not `"enc"` or `"ds2"`) |
| Header block num (byte 0) must be != 0 | `119` (`0x77`) | Pass (but this byte is the ARM reset-vector `BL` opcode, not a header field) |
| Salt area at offset 326 must be a 22-byte salt | `ffff300052e30500009af87fd0e8300080e2f87fc1e8` (ARM code bytes) | Not a salt — this is code |

The `.bin` starts directly with the **ARM vector table**: byte 0 `0x77` is the low byte of the reset-vector instruction `77 00 00 eb` = `BL` to file offset `0x1e4`. Bytes 8–31 are the remaining vectors (`aa0000eb bb0100eb e30000eb ae0200eb db0000eb 360200eb`). There is **no DSS header block** at offset 0. The `.bin` is a **raw ARM firmware image, readable code and strings at rest** — it is plaintext because it was never encrypted with the DSS crypto. The DSS crypto is for the recorder's voice-recording audio files; the firmware image is a separate, unencrypted artifact.

**Therefore:** the "decrypt" in `DssDecryptFileProc` does not operate on the firmware `.bin` at all. It operates on DSS audio files (`.dss`/`.ds2`/`.enc`). The firmware update path does not call it on the `.bin`. The plaintext puzzle is resolved by recognising that there are two separate file domains (firmware image vs DSS audio) sharing one firmware image, and only the audio domain uses the DSS crypto.

**What this corrects in DM5-B:** DM5-B §8 (and the summary's "update engine" description) presented `DssDecryptFileProc` as the validator of the firmware `.bin`. That attribution is withdrawn. The DSS functions are real and correctly described in §2, but their role is audio-file crypto, not firmware validation. DM5-B's update-engine *step sequence* (unmount → locate → remount → Step 1 repartition + `f_mkfs` → Step 2 program update → eMMC Boot End), recovered from log strings, is confirmed by the code map in §5 — but the "validated by DssDecryptFileProc" link in that sequence is not supported.

---

## 5. The actual update-engine CODE (not just strings)

The update engine is Thumb code in VA `0x1b4000`–`0x1b5000` (file `0x1c4000`–`0x1c5000`). It was located by an ADR scan for references into the engine's string block (VA `0x1b4854`–`0x1b5000`): 40+ ADR hits map the functions below. The engine's code was disassembled with the recursive-descent Thumb disassembler (`run-DM5-C/dis_update*.txt`, `dis_bkpinf.txt`).

### 5.1 Function map

| Function | VA | File | Role |
|---|---|---|---|
| Path builder ("b:/system/" + name) | `0x1b4654` | `0x1c4654` | Builds a destination path in a caller buffer (22 instructions) |
| Path builder ("d:/system/update/" + name) | `0x1b4688` | `0x1c4688` | Builds a source path (22 instructions) |
| **File update (copy)** | **`0x1b46bc`** | `0x1c46bc` | Copies 226 files `d:/system/update/<name>` → `b:/system/<name>` (188 instructions). **No validation.** |
| Unmount / teardown | `0x1b45dc` | `0x1c45dc` | `disk_unmount` → `FSFexit` → `ITF_FileSystemEnd` → `mmcDriverExit` |
| Disk mount | `0x1b4968` | `0x1c4968` | `disk_mount` (called after format) |
| FsSetupDisk | `0x1b49ce` | `0x1c49ce` | Filesystem setup (EMMC / mSD) |
| **eMMC Boot orchestrator** | **`0x1b4b42`** | `0x1c4b42` | Step 1 (partition + `f_mkfs`) → Step 2 (program update + file copy) → eMMC Boot End (106 instructions) |
| Default-info / BKPINF restore | `0x1b4d7c` | `0x1c4d7c` | Recreates the language/ASR directory tree after format; calls the BKPINF handler (133 instructions) |
| **Program-update trigger** | **`0x2806c`** | `0x3806c` | Posts a mailbox message to another task (27 instructions). **The actual programming/validation is in the receiving task — not located.** |
| `FUN_00068ffc` (UpDate Conrol) | `0x68ffc` | `0x78ffc` | Update-control state machine (Thumb; 12-entry counter, log via `0x68ce8`). See §5.4. |

Helpers used by the engine: `0x125cf0` = **memcpy** (DM5-B had identified it as a UTF-8 encode function from a pair — that identification is wrong; its use here, copying paths, the salt, and 3-byte self-ids, is `memcpy`), `0x125ca8` = `strlen`, `0x126c70` = `memcmp`, `0x1399ce` = `dss_fopen`, `0x139af6` = `dss_fread`, `0x139ab2` = `dss_fwrite`, `0x139a8c` = `dss_fclose`, `0x13a746` = `dss_fstat`, `0x13a374` = EOF check, `0x13a042` = seek, `0x11d118` = malloc, `0x11d164` = free, `0x11e444` = log/print, `0x1268ac` = zero-fill(buffer, len), `0x12cb78` = snprintf-like formatter, `0xf072` = `strcmp`, `0x148900` = fill-with-`0xFF`.

### 5.2 The file-copy function `0x1b46bc` — what it does (and does not do)

This is the "Step 2 / `emmc_div_data_write`" step (the log string "step: emmc_div_data_write()" is printed immediately before this function is called from the orchestrator). It:

1. Loops a counter from **0 to 225** (`cmp r0, #0xe2` = 226 iterations), indexing a **table of 226 file-name pointers** (`ldr r1, [table, counter*4]`).
2. For each entry, builds the source path `d:/system/update/<name>` (via `0x1b4688`) and opens it for reading (`"r"`). If the open fails, it returns −1.
3. Builds the destination path `b:/system/<name>` (via `0x1b4654`), calls the unmount/teardown `0x1b45dc` on it, then opens it for writing (`"w"`). If the open fails, it returns −1.
4. Copies the file in **10 KB chunks** (`5 << 11` = 10240 bytes per `dss_fread`/`dss_fwrite`), accumulating the total in `r6`. There is a **256 MB total size limit**: if `r6 > 0x10000000`, it sets an error (−1) and stops. A short read is only accepted at EOF (checked via `0x13a374`); a short write (bytes written != bytes read) is an error.
5. Closes both files, logs `step: update file ********  %s` with the source path, increments the counter, and repeats. Returns 0 on success.

**It contains no header read, no version read, no checksum, no signature check, and no call to any `DssCrypt*` function.** It is a plain file copier. The `.bin` (`t2020_firm.bin`) is just one of the 226 table entries — it is copied like any other file. (The string `"system/update/t2020_firm.bin"` exists at file `0x2d30d` / `0x4234b4` but is not referenced by ADR or by a literal pool from nearby code; **[inference]** it is reached through the 226-entry file table, i.e. the name is a table entry, not a hardcoded path in the copy function.)

### 5.3 The eMMC Boot orchestrator `0x1b4b42` and the mailbox trigger `0x2806c`

The orchestrator (`0x1b4b42`, 106 instructions) runs the sequence DM5-B recovered from strings, now confirmed in code:

1. Log `****** eMMC Boot Start ******`, `<<Step1 partition div>>`, `---------- Close FileSystem ----------`; call unmount `0x1b4586`; call `FsSetupDisk` `0x1b49ce`.
2. Log `---------- Partition Devide ----------`, `step: f_mkfs()`; call `0x1a5da0` (the `f_mkfs` wrapper).
3. Log `---------- Drive mount ---------------`; call `disk_mount` `0x1b4968`.
4. Log `<<Step2 update>>`, `---------- Program Update ------------`; call **`0x2806c`**.
5. Log `---------- file Copy -----------------`, `step: emmc_div_data_write()`; call the file-copy function `0x1b46bc`.
6. Call `0x11d208`, call unmount `0x1b4586`, log `****** eMMC Boot End ******`.

**The program-update trigger `0x2806c`** (VA `0x2806c`, file `0x3806c`, 27 instructions) is a small wrapper: it calls `0x12caec` with a message/task object and a parameter, checks the result, then calls `0x12ca9c` (with a 0x11 = 17-byte argument and an output at `sp+4`), and returns −1 unless the output equals 1. **[inference]** These are T-Kernel mailbox/message calls (`tk_snd_mbx` / `tk_rcv_mbx` family): `0x2806c` posts a "program update" message to another task and waits for a completion value. The actual firmware programming — and any validation of the `.bin` — happens in the **receiving task**, whose code was **not located** in this pass. This matches DM5-B's finding that the dispatch is mailbox-mediated and explains why a static search for the `.bin` handling found no direct code path.

### 5.4 The UpDate Conrol state machine `FUN_00068ffc`

`FUN_00068ffc` (VA `0x68ffc`, file `0x78ffc`) disassembles as coherent Thumb-1: `push {r4-r7, lr}`, `sub sp, #0x54`, literal loads, a `cmp r1, #0x41` ('A') / `movs r1, #0x55` ('U') sequence, a **12-entry counter** (`cmp r0, #0xc`, wrap to 0), calls to `0x68dc2` / `0x68d1e` / `0x68ce8`, and the log call `FUN_00068ce8(obj, string, 0x370)` with the literal `0x00002038` = the "UpDate Conrol OPEN" string (the one genuine xref DM5-B found — it is a Thumb LDR-literal, which is why it appeared under the ARM model as well). This is the update-control task's entry/state machine (the `up open` / `up close` / `up log` / `up set` / `up number` console commands documented by DM5-B belong to this module). Its callees (`0x68dc2`, `0x68d1e`, `0x68ce8`) were not disassembled in this pass. **How the engine is entered** (console `up open` vs a mailbox message from the USB/MSC task vs a flag) was **not determined** — the entry path into `FUN_00068ffc` / the orchestrator `0x1b4b42` was not traced. This is an open question (§7). **Correction to DM5-B:** the names `TrgtCtrlBeginUpdateRequest` / `EnableUpdate` / `EndUpdateRequest` are display-control functions, not firmware-update functions — do not use them for the update path (DM5-B already corrected this; it is repeated here because the names are tempting).

### 5.5 The BKPINF / default-info restore `0x1b4d7c`

The function at VA `0x1b4d7c` (file `0x1c4d7c`, 133 instructions) runs after the format: it unmounts, sets up the filesystem, mounts, allocates a **64 KB T-Kernel memory pool** (`tk_get_mpl`, `0x10000` bytes, via `0x13885c`), logs `"UpdateDefaultInfo_BKPINF"`, calls `0x1483f8` (the BKPINF/default-info handler — not disassembled), logs `"file update"`, and then calls `0x13a242` (a path-creation / ensure-exists operation) on a long list of paths:

- `b:/system/ol_guide/cz`, `dk`, `nl`, `pl`, `se` (language guides)
- `b:/system/nuance/asr/ctx/CZC`, `DAD`, `DUN`, `PLP`, `SWS`
- `b:/system/nuance/asr/models/acmods/{CZC,DAD,DUN,PLP,SWS}`
- `b:/system/nuance/asr/models/clc/{CZC,DAD,DUN,PLP,SWS}`
- `b:/system/nuance/asr/models/ddg2p/{CZC,DAD,DUN,PLP,SWS}` (and more below the disassembly cutoff)

**[inference]** This is a **post-format restore**: after Step 1 wipes the eMMC filesystem with `f_mkfs`, this function recreates the directory tree (language guides + Nuance ASR models) and restores the default info block (`UpdateDefaultInfo_BKPINF`). The BKPINF is a **device-side** backup/default info that the device restores itself; it is not supplied by the host updater. A replacement updater must not interfere with this step (it runs on the device, after the host's job is done), but it also does not need to provide the BKPINF. The exact contents/semantics of the BKPINF (what `0x1483f8` reads/writes) were not determined — see §7.

---

## 6. What a replacement updater must do / must not do

Based on DM5-A (host side), DM5-B (device side, corrected here), and this pass:

**Must do (established):**
- Copy `t2020_firm.bin` **byte-identical** to `\System\Update\` (the device path `D:/system/update/t2020_firm.bin`). The file-copy step does no transformation — it copies the file as-is — so the file the device reads is exactly what the host placed there.
- Send **E4 00** (status/query, 256 bytes in) then **E4 03** (start update, 300 s timeout) via `IOCTL_SCSI_PASS_THROUGH`, in that order (DM5-A). The 300 s timeout matches the full repartition + reflash.
- Use the exact CDBs from DM5-A (E4 03: opcode `0xE4`, sub-command `0x03`, all other CDB bytes zero, no data, 300 s timeout).

**Must not do / must not assume:**
- **Do not repackage, encrypt, or wrap the `.bin` in a DSS container.** The device does not expect a DSS file; it expects the raw ARM image. Wrapping it would break the update (the file-copy step would copy the wrapper, and the consumer of `t2020_firm.bin` would read a DSS header instead of an ARM vector table).
- **Do not assume the absence of a check.** No signature/checksum/version check was found in the file-copy and orchestrator code, but the mailbox receiving task (`0x2806c` target) and the bootloader were not examined. A replacement updater should be tested against the real device with the genuine `.bin` first (the known-good path), and only then used to probe whether a modified `.bin` is accepted.
- **Do not clobber the BKPINF / default info.** The device restores its own default info after the format (§5.5). A replacement updater does not provide it and should not try to overwrite `b:/system/` contents other than through the normal update-file mechanism.
- **Do not send E4 03 before the file is fully in place.** The engine locates the file after the command; a partial file would be copied and (if no check exists) installed.

**Open risk for a replacement updater (the honest statement):** if the mailbox receiving task or the bootloader *does* verify the `.bin` (e.g. a CRC over a header field, a version comparison against the running firmware, or a signature), a replacement updater that delivers a modified or differently-versioned `.bin` would fail at that point, and the failure mode is unknown (it could abort cleanly or leave the device in a partially-updated state). The next probes in §7 are designed to close this gap before anyone relies on the "no check" reading.

---

## 7. Open questions, with precise next probes

1. **Is there any validation of `t2020_firm.bin` in the mailbox receiving task?** (The central remaining question for Robbie's "is it signed".) *Probe:* identify the task that receives the `0x2806c` message. Trace `0x12caec` / `0x12ca9c` (the mailbox send/receive wrappers) to find the destination mailbox and the task that `tk_rcv_mbx`'s on it; disassemble that task's handler and look for a read of `t2020_firm.bin` followed by a checksum/signature/version comparison before any write. If no such code exists, the "no check" reading is confirmed for the update path.
2. **Does the bootloader verify `t2020_firm.bin` at the next boot?** *Probe:* disassemble the reset/boot code (part1, file `0x0`–`0x10000`, reset entry at file `0x1e4`) and the code that loads `t2020_firm.bin` from the filesystem at boot; look for a header/checksum/version read before jumping to it. (This is also the code that decides whether the update "takes".)
3. **What are the exact 3-byte self-id values?** (`0x3001ac14`, `0x3001ac18`, `0x3001b0b0`.) *Probe:* find the ROM→RAM `.data` copy routine. Leads: the literal-pool word `0x30010000` occurs at file offsets `0x4e89e`, `0x6953e`, `0xa75778`, `0xb7bcc6`. Disassemble the code around those pools to find the copy loop and read the initial values it copies to `0x3001ac14`/`0x3001ac18`/`0x3001b0b0`. This resolves H1 vs H2 (§2.3). (This matters for DSS audio tooling, not for the firmware update.)
4. **How is the update engine entered?** *Probe:* find the callers of the orchestrator `0x1b4b42` and of `FUN_00068ffc` — search for `bl`/`blx` to `0x1b4b42` and `0x68ffc` (Thumb) and for the mailbox message that the USB/MSC task posts when E4 03 arrives. This connects the E4 03 command to the engine and confirms the trigger chain end-to-end.
5. **What does the BKPINF handler `0x1483f8` read/write?** *Probe:* disassemble `0x1483f8` and its callees; identify the BKPINF data (where it lives on eMMC, what fields it has, whether it carries a version or a checksum). This determines whether a replacement updater must preserve anything.
6. **Confirm the AES key size.** *Probe:* the KDF outputs a 16-byte key, which points to AES-128, but confirm by tracing the key-length argument passed to `0x18448` from the KDF `0x12054`/`0x120a6` (the `r1` argument at the call site) and by checking which round count the stream core `0x120f8` uses.
7. **Live USB trace (unchanged from DM5-B §9, still needs Robbie's hardware and decision).** Capture E4 00/E4 03 traffic with usbmon/Wireshark on the real recorder while the genuine updater runs. This would confirm the host-side CDBs and, if the device returns data or status, reveal any device-side response. Do not assume this is authorised — it was offered and not taken up.

---

## 8. Method notes (why this pass looks different from DM5-B)

- **The firmware mixes ARM and Thumb code, and Ghidra's ARM-only auto-analysis mis-decoded all Thumb functions as ARM.** DM5-B's "7,619 functions, all ARM, 0 Thumb" is wrong — an analyzer artifact. The DSS Proc functions, the update engine, and the crypto are all Thumb-1. This was proven by Capstone disassembly (e.g. `FUN_00068ffc` decodes as perfectly coherent Thumb with `push {r4-r7, lr}`, `ldr r0, [pc, #imm]`, `cmp r1, #0x41`, and the log call with the literal `0x00002038` = "UpDate Conrol OPEN").
- **The addressing mechanism is Thumb ADR (PC-relative, ±1 KB), not absolute-address words.** This explains DM5-B's "no xrefs" finding: the strings are reached by ADR, which leaves no absolute word in the file. It is a partial answer to Robbie's load-address/MMU challenge (the missing xrefs are a Thumb+ADR effect, not necessarily a wrong base) — flag it to DM5-D rather than asserting the base question settled. The base 0xFFFF0000 is still supported by the genuine "UpDate Conrol OPEN" xref (a Thumb LDR-literal), but DM5-B's function map and decompilations of Thumb functions are unreliable and should not be cited as ARM semantics.
- **The Ghidra decompiler fails on the Thumb functions** in this image: all 25 Thumb functions created in a DM5C project copy decompile to `halt_baddata()` ("Control flow encountered bad instruction data"), while an original ARM function decompiles correctly. The program context (TMode=1) was verified set at the function addresses, but the decompiler still failed (root cause not found; the decompiler recorded a wrong function size in its debug XML). **Decision taken in this pass: analyse from assembly (Ghidra listings + Capstone recursive descent) instead of fighting the decompiler.** Assembly is correct, complete, and gives exact constants, offsets, and comparisons. All findings above come from assembly.
- **A recursive-descent Thumb disassembler was written for this pass** (`run-DM5-C/thumb_dis.py`, Capstone 5.0.7): follows branches, stops at returns, records calls, resolves ADR targets and LDR-literal words. It was validated against the known-good `FUN_00068ffc` disassembly and against the ADR string references. A naive linear sweep desyncs where code and strings are interleaved (e.g. at VA `0x74ae` the bytes are the string `"C0[HELP] Dss:\r\n"`), so entry points were found by prologue patterns and control-flow following, not linear sweep.
- **Ghidra project handling:** the shared DM5B project was only ever opened read-only (`-process … -noanalysis`, scripts that only read). DM5-C worked in its own copy (`run-DM5-C/ghidra_proj/DM5C`, copied from `DM5B.rep`, 480 MB), where 25 Thumb functions were created in VA `[0x7000, 0x12000)` and the mis-decoded ARM functions in that range were removed. DM5-D's copy was not touched. Headless invocation that works: `JAVA_HOME=~/tools/jdk-25.0.5+8`, `PATH=$JAVA_HOME/bin:$PATH`, `GHIDRA_HEADLESS_MAXMEM=4G`, `analyzeHeadless <projDir> <projName> -process part2_main.bin -noanalysis -scriptPath <dir> -postScript <Script> <args…>` (note: `-script` is not a valid flag; use `-postScript`).
- **Corrections to DM5-B's function identifications (from assembly evidence):** `0x125cf0` is `memcpy`, not a UTF-8 encode function (its use copying paths, the salt, and 3-byte self-ids is `memcpy`); `0x1388d0` is ARM `memcpy`, not a crypto init (confirmed by ARM disassembly); `0x1268ac` is a zero-fill(buffer, len); `0x148900` is a fill-with-`0xFF`. The `TrgtCtrl*` names are display-control, not firmware-update (DM5-B already corrected this).

## 9. Files produced in this pass

Workdir `~/workspace/agent-trees/run-DM5-C/`:

- `REPORT-DM5-C.md` — this report (in `~/workspace/agent-trees/`).
- `thumb_dis.py` — recursive-descent Thumb disassembler (Capstone) used for all function analysis.
- `dis_encrypt.txt` — `DssEncryptFileProc` (VA `0xbad2`, 463 instructions).
- `dis_decrypt.txt` — `DssDecryptFileProc` (VA `0xc20a`, 401 instructions).
- `dis_update_main.txt` — file-copy function (VA `0x1b46bc`, 188 instructions).
- `dis_update_boot.txt` — eMMC Boot orchestrator (VA `0x1b4b42`, 106 instructions).
- `dis_update_mount.txt` — disk-mount function (VA `0x1b4968`).
- `dis_update1/2/3/4.txt` — partition/volume + path-builder helpers.
- `dis_progupdate.txt` — program-update trigger (VA `0x2806c`, 27 instructions).
- `dis_bkpinf.txt` — default-info / BKPINF restore (VA `0x1b4d7c`, 133 instructions).
- `dis_crypt_ef20/ef60/efaa/eff4/f018/bab8.txt` — `DssCrypt*` functions and the byte-swap helper.
- `dis_crypt2_12054/120a6/120f8/12164/1229a/122ce/1232a.txt` — KDF, AES stream cores, salt helpers.
- `dis_aes.txt` — AES key expansion + block cipher (VA `0x18448`, 1,479 instructions).
- `dis_hash.txt` — hash/key-mix (VA `0x1aeee`, 69 instructions).
- `probe_dss.txt`, `decomp_dsscore.txt`, `decomp_callees.txt` — Ghidra xref probe and the `DssCoreTsk` message-helper decompilations.
- `ghidra_proj/DM5C` — DM5-C's working copy of the Ghidra project (25 Thumb functions created in `[0x7000, 0x12000)`).
- `ghidra_scripts/` — `C_Listing`, `C_ProbeDss`, `C_FuncList`, `C_Decompile`, `C_ThumbAnalyze`, `C_ClearTest`, `C_CtxTest`, `C_DecompTest`, `C_DecompDebug` (headless Ghidra scripts).
- `listing_b000_d000.txt`, `listing_7400.txt` — Ghidra listings for the DSS/console regions.

## 10. Summary for the parent agent / Robbie

- **Robbie's question answered:** the device does **not** verify the firmware image with a digital signature. The only verification crypto in the firmware is symmetric AES for DSS audio files, and the firmware `.bin` is not a DSS file — it is a raw, plaintext ARM image that would fail every DSS check. The update engine copies it as an ordinary file with no validation in the copy step. No firmware-version check was found in the examined code, so a different genuine Olympus version would most likely be accepted — but the mailbox receiving task and the bootloader were not examined, and that is where a check could hide.
- **The DSS verification (for audio files) is fully documented:** AES (almost certainly AES-128), password-derived key (4–16 chars), 16-byte salt stored at file offset 326, custom KDF (XOR + AES block), 300-byte AES key-schedule context, per-block byte-swap (endianness), and a 4-byte Verify that checks the password, not the image. Header checks: block num (byte 0, != 0), self-id (bytes 1–3, 3-byte `memcmp` against a RAM constant — exact bytes unresolved), version id (bytes 4–5, LE u16: **exact-match** 0/1 for `.dss`, exactly 2 for `.ds2`/Decrypt — not a minimum or range), size a multiple of 512.
- **The update engine code is mapped:** file copy (`0x1b46bc`, 226 files, 10 KB chunks, 256 MB limit, no validation), eMMC Boot orchestrator (`0x1b4b42`, Step 1 `f_mkfs` → Step 2 program-update trigger + file copy), BKPINF/default-info restore (`0x1b4d7c`, recreates the language/ASR directory tree after format), and the program-update trigger (`0x2806c`, a mailbox post whose receiving task was not located).
- **Correction to DM5-B:** `DssDecryptFileProc` does not validate the firmware `.bin`; DM5-B's "0 Thumb" is wrong; `0x125cf0` is `memcpy`, not UTF-8 encode; `0x1388d0` is ARM `memcpy`, not a crypto init.
- **Next step:** the mailbox receiving task (§7 Q1) and the bootloader's handling of `t2020_firm.bin` (§7 Q2) are the two places a firmware check could hide. Those are the precise next probes before anyone relies on the "no check" reading.
