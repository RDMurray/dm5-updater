#ifndef EM1D_LCDC_IMC_H
#define EM1D_LCDC_IMC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t h_total;
    uint16_t h_active;
    uint16_t h_sync;
    uint16_t h_porch;
    uint16_t v_total;
    uint16_t v_active;
    uint16_t v_sync;
    uint16_t v_porch;
} lcdc_timing_t;

void lcdc_imc_init(const lcdc_timing_t *timing, uint16_t *fb_rgb565_uncached);
void lcdc_imc_set_fb(uint16_t *fb_rgb565_uncached);

#ifdef __cplusplus
}
#endif

#endif /* EM1D_LCDC_IMC_H */
