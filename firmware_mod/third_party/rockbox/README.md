# Vendored Rockbox `lib/rbcodec` Subset

- **Upstream repository:** https://github.com/Rockbox/rockbox
- **Pinned commit:** `13a4ff189b521dac30e00b8c6f218b04bcb35278`
- **License:** GNU General Public License v2 or later (see `COPYING` and per-library `COPYING`/`LICENSE` files)

## Included Components
- `lib/rbcodec/codecs/`: `wav.c`, `aiff.c`, `flac.c`, `vorbis.c`, `opus.c`, `aac.c`, `aac_bsf.c`, `alac.c`, `mpa.c`, `wavpack.c`
- `lib/rbcodec/codecs/lib/`: `codeclib.h`, `ffmpeg_bitstream.c`, `fft-ffmpeg.c`, `mdct.c`, `mdct_lookup.c`, ARM helpers
- `lib/rbcodec/codecs/libpcm/`: Linear PCM (8/16/24/32-bit), IEEE float, IMA/MS/OKI/Yamaha/SWF ADPCM, G.711 A-law/u-law
- `lib/rbcodec/codecs/libffmpegFLAC/`: Fixed-point FLAC decoder (+ ARMv6 assembly)
- `lib/rbcodec/codecs/libtremor/`: Integer Ogg Vorbis decoder
- `lib/rbcodec/codecs/libopus/`: Fixed-point Opus decoder (+ ARMv5e/v6 CELT/SILK assembly)
- `lib/rbcodec/codecs/libm4a/`, `libfaad/`, `libalac/`: MP4/M4A demuxer, AAC-LC/HE-AAC, and ALAC decoders
- `lib/rbcodec/codecs/libmad/`: Fixed-point MPEG-1/2/2.5 Layer I/II/III decoder (+ ARMv5e/v6 assembly)
- `lib/rbcodec/codecs/libwavpack/`: Fixed-point WavPack decoder (+ ARM assembly)
- `lib/rbcodec/metadata/` & `lib/rbcodec/dsp/` headers + `lib/fixedpoint/`
