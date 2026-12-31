#ifndef RBCODECPLATFORM_H_INCLUDED
#define RBCODECPLATFORM_H_INCLUDED

#ifndef __ASSEMBLER__

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <limits.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <ctype.h>
#include <assert.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>

#define CODEC_HEADER

#define MEM_ALIGN_UP(x)   (((x) + (MEM_ALIGN_SIZE - 1)) & ~(size_t)(MEM_ALIGN_SIZE - 1))
#define MEM_ALIGN_DOWN(x) ((x) & ~(size_t)(MEM_ALIGN_SIZE - 1))

#ifndef DEBUGF
#define DEBUGF(...) do { } while (0)
#endif
#ifndef LDEBUGF
#define LDEBUGF(...) do { } while (0)
#endif
#ifndef LOGF
#define LOGF(...) do { } while (0)
#endif
#ifndef debugf
#define debugf(...) do { } while (0)
#endif
#ifndef logf
#define logf(...) do { } while (0)
#endif
#ifndef panicf
#define panicf(...) do { } while (0)
#endif

#ifndef LIKELY
#define LIKELY(x) __builtin_expect(!!(x), 1)
#endif
#ifndef UNLIKELY
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#endif

/* Rockbox audio.h optional input-source macros */
#define HAVE_MIC_IN_(...)
#define HAVE_LINE_IN_(...)
#define HAVE_FMRADIO_IN_(...)
#define HAVE_SPDIF_IN_(...)
#define HAVE_FMRADIO_REC_(...)
#define HAVE_AUDIO_INPUT_(...)
#define IF_MIC_IN(...)
#define IF_LINE_IN(...)
#define IF_FMRADIO_IN(...)
#define IF_SPDIF_IN(...)

#ifndef SHAREDBSS_ATTR
#define SHAREDBSS_ATTR
#endif
#ifndef SHAREDDATA_ATTR
#define SHAREDDATA_ATTR
#endif
#ifndef IBSS_ATTR_FLAC
#define IBSS_ATTR_FLAC
#endif
#ifndef ICODE_ATTR_FLAC
#define ICODE_ATTR_FLAC
#endif
#ifndef IBSS_ATTR_DEMAC
#define IBSS_ATTR_DEMAC
#endif
#ifndef IBSS_ATTR_TREMOR_LARGE_IRAM
#define IBSS_ATTR_TREMOR_LARGE_IRAM
#endif
#ifndef ICODE_ATTR_TREMOR_MDCT
#define ICODE_ATTR_TREMOR_MDCT
#endif
#ifndef ICODE_ATTR_TREMOR_NOT_MDCT
#define ICODE_ATTR_TREMOR_NOT_MDCT
#endif
#ifndef IBSS_ATTR_FAAD_LARGE_IRAM
#define IBSS_ATTR_FAAD_LARGE_IRAM
#endif
#ifndef ICODE_ATTR_FAAD
#define ICODE_ATTR_FAAD
#endif
#ifndef ICONST_ATTR_FAAD
#define ICONST_ATTR_FAAD
#endif
#ifndef IBSS_ATTR_MPC_LARGE_IRAM
#define IBSS_ATTR_MPC_LARGE_IRAM
#endif
#ifndef ICODE_ATTR_ALAC
#define ICODE_ATTR_ALAC
#endif
#ifndef IBSS_ATTR_WAVPACK
#define IBSS_ATTR_WAVPACK
#endif
#ifndef ICODE_ATTR_WAVPACK
#define ICODE_ATTR_WAVPACK
#endif

static inline uint16_t rb_swap16(uint16_t x) {
    return (uint16_t)((x << 8) | (x >> 8));
}
static inline uint32_t rb_swap32(uint32_t x) {
    return ((x & 0x000000FFu) << 24) |
           ((x & 0x0000FF00u) << 8)  |
           ((x & 0x00FF0000u) >> 8)  |
           ((x & 0xFF000000u) >> 24);
}
static inline uint64_t rb_swap64(uint64_t x) {
    return ((uint64_t)rb_swap32((uint32_t)x) << 32) |
           (uint64_t)rb_swap32((uint32_t)(x >> 32));
}

#ifndef swap16
#define swap16(x) rb_swap16((uint16_t)(x))
#endif
#ifndef swap32
#define swap32(x) rb_swap32((uint32_t)(x))
#endif
#ifndef swap64
#define swap64(x) rb_swap64((uint64_t)(x))
#endif

#ifndef htole16
#define htole16(x) ((uint16_t)(x))
#endif
#ifndef htole32
#define htole32(x) ((uint32_t)(x))
#endif
#ifndef htole64
#define htole64(x) ((uint64_t)(x))
#endif
#ifndef letoh16
#define letoh16(x) ((uint16_t)(x))
#endif
#ifndef letoh32
#define letoh32(x) ((uint32_t)(x))
#endif
#ifndef letoh64
#define letoh64(x) ((uint64_t)(x))
#endif
#ifndef htobe16
#define htobe16(x) swap16(x)
#endif
#ifndef htobe32
#define htobe32(x) swap32(x)
#endif
#ifndef htobe64
#define htobe64(x) swap64(x)
#endif
#ifndef betoh16
#define betoh16(x) swap16(x)
#endif
#ifndef betoh32
#define betoh32(x) swap32(x)
#endif
#ifndef betoh64
#define betoh64(x) swap64(x)
#endif

#ifndef htobe16_c
#define htobe16_c(x) ((((uint16_t)(x) & 0x00ffu) << 8) | (((uint16_t)(x) & 0xff00u) >> 8))
#endif
#ifndef htobe32_c
#define htobe32_c(x) ((((uint32_t)(x) & 0x000000ffu) << 24) | (((uint32_t)(x) & 0x0000ff00u) << 8) | \
                      (((uint32_t)(x) & 0x00ff0000u) >> 8)  | (((uint32_t)(x) & 0xff000000u) >> 24))
#endif
#ifndef htole16_c
#define htole16_c(x) ((uint16_t)(x))
#endif
#ifndef htole32_c
#define htole32_c(x) ((uint32_t)(x))
#endif
#ifndef swap16_c
#define swap16_c(x) htobe16_c(x)
#endif
#ifndef swap32_c
#define swap32_c(x) htobe32_c(x)
#endif

#ifndef le16toh
#define le16toh(x) letoh16(x)
#endif
#ifndef le32toh
#define le32toh(x) letoh32(x)
#endif
#ifndef be16toh
#define be16toh(x) betoh16(x)
#endif
#ifndef be32toh
#define be32toh(x) betoh32(x)
#endif

#ifndef FOURCC
#define FOURCC(a,b,c,d) (((uint32_t)(a)<<24)|((uint32_t)(b)<<16)|((uint32_t)(c)<<8)|(uint32_t)(d))
#endif

#ifndef HZ
#define HZ 100
#endif

#endif /* !__ASSEMBLER__ */
#endif /* RBCODECPLATFORM_H_INCLUDED */
