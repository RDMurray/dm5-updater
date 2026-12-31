#include "lcdc_imc.h"
#include "mmio.h"

/* Verified LCDC timing registers (from DM-5 FUN_301827b6 and LS-100 FUN_3009986c) */
#define LCDC_START    (EM1D_LCDC_BASE + 0x10U)
#define LCDC_H_TOTAL  (EM1D_LCDC_BASE + 0x30U)
#define LCDC_H_ACTIVE (EM1D_LCDC_BASE + 0x34U)
#define LCDC_H_SYNC   (EM1D_LCDC_BASE + 0x38U)
#define LCDC_H_PORCH  (EM1D_LCDC_BASE + 0x3CU)
#define LCDC_V_TOTAL  (EM1D_LCDC_BASE + 0x40U)
#define LCDC_V_ACTIVE (EM1D_LCDC_BASE + 0x44U)
#define LCDC_V_SYNC   (EM1D_LCDC_BASE + 0x48U)
#define LCDC_V_PORCH  (EM1D_LCDC_BASE + 0x4CU)

/* IMC Layer 1 UI framebuffer (RGB565) */
#define IMC_L1_BASE   (EM1D_IMC_BASE + 0x300U)
#define IMC_L1_FB     (EM1D_IMC_BASE + 0x334U)
#define IMC_L1_STRIDE (EM1D_IMC_BASE + 0x338U)
#define IMC_L1_SIZE   (EM1D_IMC_BASE + 0x354U)

void lcdc_imc_init(const lcdc_timing_t *t, uint16_t *fb_rgb565_uncached) {
    if (!t || !fb_rgb565_uncached) return;

    mmio_write32(LCDC_START, 0U);
    mmio_write32(LCDC_H_TOTAL,  t->h_total);
    mmio_write32(LCDC_H_ACTIVE, t->h_active);
    mmio_write32(LCDC_H_SYNC,   t->h_sync);
    mmio_write32(LCDC_H_PORCH,  t->h_porch);
    mmio_write32(LCDC_V_TOTAL,  t->v_total);
    mmio_write32(LCDC_V_ACTIVE, t->v_active);
    mmio_write32(LCDC_V_SYNC,   t->v_sync);
    mmio_write32(LCDC_V_PORCH,  t->v_porch);

    mmio_write32(IMC_L1_STRIDE, (uint32_t)t->h_active * 2U);
    mmio_write32(IMC_L1_SIZE,   ((uint32_t)t->v_active << 16) | (uint32_t)t->h_active);
    mmio_write32(IMC_L1_FB,     (uint32_t)(uintptr_t)fb_rgb565_uncached);

    mmio_write32(LCDC_START, 1U);
}

void lcdc_imc_set_fb(uint16_t *fb_rgb565_uncached) {
    mmio_write32(IMC_L1_FB, (uint32_t)(uintptr_t)fb_rgb565_uncached);
}
