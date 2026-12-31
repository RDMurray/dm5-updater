#include "timer.h"
#include "aint.h"
#include "mmio.h"

extern void _tx_timer_interrupt(void);

#define TI0_CTRL (EM1D_TI0_BASE + 0x00U)
#define TI0_CNT  (EM1D_TI0_BASE + 0x04U)
#define TI0_CMP  (EM1D_TI0_BASE + 0x08U)

static volatile uint64_t g_ms_ticks = 0;

static void ti0_isr(uint32_t irq, void *ctx) {
    (void)irq;
    (void)ctx;
    g_ms_ticks++;
    _tx_timer_interrupt();
}

void timer_init(void) {
    g_ms_ticks = 0;
    aint_register(EM1D_IRQ_TI0, ti0_isr, (void *)0);
    /* Configure TI0 for 1 ms periodic tick (1000 counts @ 1 MHz ref on QEMU;
     * real EM1-D512 clock divider will be calibrated from SMU on hardware). */
    mmio_write32(TI0_CTRL, 0U);
    mmio_write32(TI0_CMP, 1000U);
    aint_enable(EM1D_IRQ_TI0);
    mmio_write32(TI0_CTRL, 1U);
}

uint64_t timer_millis(void) {
    return g_ms_ticks;
}

uint64_t timer_micros(void) {
    uint64_t ms1 = g_ms_ticks;
    uint32_t cnt = mmio_read32(TI0_CNT);
    uint64_t ms2 = g_ms_ticks;
    if (ms2 != ms1) {
        cnt = mmio_read32(TI0_CNT);
    }
    return ms2 * 1000ULL + (uint64_t)(cnt % 1000U);
}

void timer_udelay(uint32_t us) {
    uint64_t start = timer_micros();
    /* Guard against stalling if interrupts are masked */
    uint32_t spins = 0;
    while ((timer_micros() - start) < (uint64_t)us && spins < us * 200U + 1000U) {
        __asm__ volatile("nop");
        ++spins;
    }
}
