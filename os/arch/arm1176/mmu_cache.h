#ifndef EM1D_MMU_CACHE_H
#define EM1D_MMU_CACHE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void mmu_init_and_enable(void);

void dcache_clean_range(const void *addr, size_t len);
void dcache_invalidate_range(void *addr, size_t len);
void dcache_clean_invalidate_range(void *addr, size_t len);
void icache_invalidate_all(void);
void dsb(void);
void isb(void);
void arch_wfi(void);

uint32_t arch_read_sctlr(void);
uint32_t arch_read_fpexc(void);

#ifdef __cplusplus
}
#endif

#endif /* EM1D_MMU_CACHE_H */
