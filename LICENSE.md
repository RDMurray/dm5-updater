# Licensing

## Project License (GPLv2)

**This project as a whole — including the compiled Folder Mode firmware overlay (`firmware_mod`) — is covered by the GNU General Public License, Version 2 (GPLv2)** because it incorporates and statically links GPLv2-licensed audio decoder code from [Rockbox](https://www.rockbox.org/) (`firmware_mod/third_party/rockbox/`).

The full text of the GNU General Public License, Version 2 is provided in [`firmware_mod/third_party/rockbox/COPYING`](firmware_mod/third_party/rockbox/COPYING).

## Original Code (MIT License)

All original code authored for this repository (excluding third-party code under `firmware_mod/third_party/` and GPL-licensed integrations such as QEMU machine code in `emulator/qemu/`) is dual-usable under the **MIT License** below when used independently of GPL-covered components:

```text
MIT License

Copyright (c) 2026 Robbie Murray

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Third-Party Components

- **Rockbox `lib/rbcodec`** (`firmware_mod/third_party/rockbox/`): Licensed under the **GNU General Public License, Version 2 or later (GPLv2+)**, with individual codec libraries (`libpcm`, `libffmpegFLAC`, `libtremor`, `libopus`, `libm4a`, `libfaad`, `libalac`, `libmad`, `libwavpack`) under GPLv2+ or GPLv2-compatible permissive licenses (BSD/MIT/LGPL) as noted in their respective headers and `LICENSE` files. See [`firmware_mod/third_party/rockbox/COPYING`](firmware_mod/third_party/rockbox/COPYING) and [`firmware_mod/third_party/rockbox/README.md`](firmware_mod/third_party/rockbox/README.md).
- **QEMU machine model** (`emulator/qemu/hw/arm/olympus_dm5.c`): Licensed under the **GNU General Public License, Version 2 or later (GPLv2+)** for compatibility with upstream QEMU.
- **Stock Olympus firmware**: Not included in this repository; original Olympus firmware binaries remain the property of their respective copyright holders.
