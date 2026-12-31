#ifndef RBCODECCONFIG_H_INCLUDED
#define RBCODECCONFIG_H_INCLUDED

#define ROCKBOX 1
#define ROCKBOX_DM5_OVERLAY 1
#define CPU_ARM 1
#define CPU_ARM_CLASSIC 1
#define ARM_ARCH 6
#define ARM_ARCH_MAJOR 6
#define ROCKBOX_LITTLE_ENDIAN 1
#define NUM_CORES 1

#define DSP_OUT_MIN_HZ     44100
#define DSP_OUT_DEFAULT_HZ 44100
#define DSP_OUT_MAX_HZ     48000

#define MEM_ALIGN_SIZE 16
#define CACHEALIGN_SIZE 32
#define MAX_PATH 260
#define CONFIG_CODEC SWCODEC

#ifndef ICONST_ATTR
#define ICONST_ATTR
#endif
#ifndef ICODE_ATTR
#define ICODE_ATTR
#endif
#ifndef IBSS_ATTR
#define IBSS_ATTR
#endif
#ifndef IDATA_ATTR
#define IDATA_ATTR
#endif
#ifndef INIT_ATTR
#define INIT_ATTR
#endif
#ifndef INITDATA_ATTR
#define INITDATA_ATTR
#endif
#ifndef MEM_ALIGN_ATTR
#define MEM_ALIGN_ATTR
#endif
#ifndef CACHEALIGN_ATTR
#define CACHEALIGN_ATTR
#endif
#ifndef BEGIN_ARM_ASM_SYNTAX_UNIFIED
#define BEGIN_ARM_ASM_SYNTAX_UNIFIED
#define END_ARM_ASM_SYNTAX_UNIFIED
#endif

/* MAD / FLAC / general fixed-point configuration (Opus uses its own libopus/config.h) */
#ifndef FIXED_POINT
#define FIXED_POINT 1
#endif
#ifndef FPM_ARM
#define FPM_ARM 1
#endif
#ifndef ARM_PROFILE_MICRO
#define ARM_PROFILE_MICRO 1
#define ARCH_PROFILE 0
#endif
#ifndef CONFIG_CPU
#define CONFIG_CPU 0
#define PP5022 1
#define PP5024 2
#endif

#ifdef __ASSEMBLER__
    .syntax unified
.macro ldmpc cond="", order="ia", regs
    ldm\order\cond sp!, { \regs, pc }
.endm
.macro ldrpc cond=""
    ldr\cond pc, [sp], #4
.endm
#else
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <limits.h>
#include <inttypes.h>
#include <unistd.h>
#endif

#endif /* RBCODECCONFIG_H_INCLUDED */
