#include "mmu_cache.h"

/* Static L1 (16 KiB, 4096 x 1 MiB sections) and L2 (1 KiB, 256 x 4 KiB pages for 0xFFF00000) */
extern uint32_t __mmu_l1_table[];
extern uint32_t __mmu_l2_table[];

/* ARMv6 short-descriptor attributes:
 * Section (1 MiB): bits [1:0]=0b10, AP[1:0]=[11:10]=01 (priv RW), Domain=[8:5]=0,
 *   TEX[2:0]=[14:12], C=[3], B=[2].
 *   Normal Write-Back Cached: TEX=0, C=1, B=1 -> 0x40E
 *   Normal Non-Cacheable:     TEX=1, C=0, B=0 -> 0x1402
 *   Device (non-shared):      TEX=2, C=0, B=0 -> 0x2402  (or TEX=0,C=0,B=1 -> 0x406 shared dev)
 * Small page (4 KiB): bits [1:0]=0b10, AP=[5:4]=01, C=1, B=1 -> 0x1E (wait: small page AP is [5:4], C=[3], B=[2])
 */
#define L1_SECT_CACHE_WB    (0x0000040EU) /* AP=01, Domain=0, C=1, B=1, Section */
#define L1_SECT_NORMAL_NC   (0x00001402U) /* TEX=1, AP=01, C=0, B=0, Section */
#define L1_SECT_DEVICE      (0x00000406U) /* TEX=0, AP=01, C=0, B=1, Section (Shared Device) */
#define L1_COARSE_TABLE     (0x00000001U) /* Coarse L2 page table pointer */

#define L2_SMALL_CACHE_WB   (0x0000001EU) /* AP=01 (priv RW), C=1, B=1, 4 KiB Small Page */

void dsb(void) {
    uint32_t zero = 0;
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" :: "r"(zero) : "memory");
}

void isb(void) {
    uint32_t zero = 0;
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 4" :: "r"(zero) : "memory");
}

void arch_wfi(void) {
    uint32_t zero = 0;
    __asm__ volatile("mcr p15, 0, %0, c7, c0, 4" :: "r"(zero) : "memory");
}

void icache_invalidate_all(void) {
    uint32_t zero = 0;
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 0" :: "r"(zero) : "memory");
    isb();
}

void dcache_clean_range(const void *addr, size_t len) {
    uintptr_t p = ((uintptr_t)addr) & ~31U;
    uintptr_t end = (uintptr_t)addr + len;
    while (p < end) {
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(p) : "memory");
        p += 32U;
    }
    dsb();
}

void dcache_invalidate_range(void *addr, size_t len) {
    uintptr_t p = ((uintptr_t)addr) & ~31U;
    uintptr_t end = (uintptr_t)addr + len;
    while (p < end) {
        __asm__ volatile("mcr p15, 0, %0, c7, c6, 1" :: "r"(p) : "memory");
        p += 32U;
    }
    dsb();
}

void dcache_clean_invalidate_range(void *addr, size_t len) {
    uintptr_t p = ((uintptr_t)addr) & ~31U;
    uintptr_t end = (uintptr_t)addr + len;
    while (p < end) {
        __asm__ volatile("mcr p15, 0, %0, c7, c14, 1" :: "r"(p) : "memory");
        p += 32U;
    }
    dsb();
}

uint32_t arch_read_sctlr(void) {
    uint32_t v;
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(v));
    return v;
}

uint32_t arch_read_fpexc(void) {
    uint32_t v;
    __asm__ volatile("fmrx %0, fpexc" : "=r"(v));
    return v;
}

void mmu_init_and_enable(void) {
    uint32_t *l1 = __mmu_l1_table;
    uint32_t *l2 = __mmu_l2_table;

    /* Default: fault all entries */
    for (uint32_t i = 0; i < 4096U; ++i) {
        l1[i] = 0U;
    }
    for (uint32_t i = 0; i < 256U; ++i) {
        l2[i] = 0U;
    }

    /* External CS0 / Flash (0x00000000 - 0x01FFFFFF) */
    for (uint32_t i = 0x000U; i < 0x020U; ++i) {
        l1[i] = (i << 20) | L1_SECT_CACHE_WB;
    }
    /* AB0 CS2 (0x20000000) */
    l1[0x200U] = 0x20000000U | L1_SECT_DEVICE;

    /* SDRAM Cached: 56 MiB (0x30000000 - 0x337FFFFF) */
    for (uint32_t i = 0x300U; i < 0x338U; ++i) {
        l1[i] = (i << 20) | L1_SECT_CACHE_WB;
    }
    /* SDRAM Uncached DMA/FB: 8 MiB (0x33800000 - 0x33FFFFFF) */
    for (uint32_t i = 0x338U; i < 0x340U; ++i) {
        l1[i] = (i << 20) | L1_SECT_NORMAL_NC;
    }

    /* High-speed peripherals: 0x40000000 - 0x402FFFFF */
    l1[0x400U] = 0x40000000U | L1_SECT_DEVICE;
    l1[0x401U] = 0x40100000U | L1_SECT_DEVICE;
    l1[0x402U] = 0x40200000U | L1_SECT_DEVICE;

    /* UART / I2C / SDHI: 0x50000000 */
    l1[0x500U] = 0x50000000U | L1_SECT_DEVICE;

    /* DSP: 0x60000000 */
    l1[0x600U] = 0x60000000U | L1_SECT_DEVICE;

    /* MEMC: 0x80000000 */
    l1[0x800U] = 0x80000000U | L1_SECT_DEVICE;

    /* Internal SRAM: 0xA0000000 */
    l1[0xA00U] = 0xA0000000U | L1_SECT_CACHE_WB;

    /* APB peripherals: 0xC0000000 - 0xC01FFFFF */
    l1[0xC00U] = 0xC0000000U | L1_SECT_DEVICE;
    l1[0xC01U] = 0xC0100000U | L1_SECT_DEVICE;

    /* USB UDC / AINT-ext window: 0xCC000000 */
    l1[0xCC0U] = 0xCC000000U | L1_SECT_DEVICE;

    /* High vectors: map VA 0xFFFF0000 (L2 index 0xF0) -> PA 0x30000000 */
    l2[0xF0U] = 0x30000000U | L2_SMALL_CACHE_WB;
    l1[0xFFFU] = ((uintptr_t)l2 & 0xFFFFFC00U) | L1_COARSE_TABLE;

    /* Set Domain 0 = Manager (or Client = 0b01) */
    uint32_t dacr = 0x00000001U;
    __asm__ volatile("mcr p15, 0, %0, c3, c0, 0" :: "r"(dacr));

    /* Set TTBR0 and disable TTBR1 split (TTBCR = 0) */
    uint32_t ttbcr = 0U;
    uint32_t ttbr0 = ((uintptr_t)l1) & 0xFFFFC000U;
    __asm__ volatile("mcr p15, 0, %0, c2, c0, 2" :: "r"(ttbcr));
    __asm__ volatile("mcr p15, 0, %0, c2, c0, 0" :: "r"(ttbr0));

    /* Invalidate TLB and caches before enabling MMU */
    uint32_t zero = 0U;
    __asm__ volatile("mcr p15, 0, %0, c8, c7, 0" :: "r"(zero));
    __asm__ volatile("mcr p15, 0, %0, c7, c7, 0" :: "r"(zero));
    dsb();
    isb();

    /* Enable MMU (M=1), D-cache (C=1), Branch prediction (Z=1), I-cache (I=1), High Vectors (V=1) */
    uint32_t sctlr;
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(sctlr));
    sctlr |= (1U << 0) | (1U << 2) | (1U << 11) | (1U << 12) | (1U << 13);
    /* Keep strict alignment check off (A=0) and enable unaligned ARMv6 access (U=1) */
    sctlr &= ~(1U << 1);
    sctlr |= (1U << 22);
    __asm__ volatile("mcr p15, 0, %0, c1, c0, 0" :: "r"(sctlr));
    dsb();
    isb();
}
