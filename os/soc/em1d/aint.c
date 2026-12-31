#include "aint.h"
#include "mmio.h"

#define AINT_NUM_IRQS 96U

#define AINT_IEN0 (EM1D_AINT_BASE + 0x000U)
#define AINT_IEN1 (EM1D_AINT_BASE + 0x004U)
#define AINT_IDS0 (EM1D_AINT_BASE + 0x008U)
#define AINT_IDS1 (EM1D_AINT_BASE + 0x00CU)
#define AINT_MST0 (EM1D_AINT_BASE + 0x018U)
#define AINT_MST1 (EM1D_AINT_BASE + 0x01CU)
#define AINT_IIR0 (EM1D_AINT_BASE + 0x020U)
#define AINT_IIR1 (EM1D_AINT_BASE + 0x024U)
#define AINT_IEN2 (EM1D_AINT_BASE + 0x100U)
#define AINT_IDS2 (EM1D_AINT_BASE + 0x104U)
#define AINT_MST2 (EM1D_AINT_BASE + 0x10CU)
#define AINT_IIR2 (EM1D_AINT_BASE + 0x110U)

typedef struct {
    aint_isr_t fn;
    void *ctx;
} aint_entry_t;

static aint_entry_t g_handlers[AINT_NUM_IRQS];

void aint_init(void) {
    /* Mask and clear all 96 IRQs. */
    mmio_write32(AINT_IDS0, 0xFFFFFFFFU);
    mmio_write32(AINT_IDS1, 0xFFFFFFFFU);
    mmio_write32(AINT_IDS2, 0xFFFFFFFFU);
    mmio_write32(AINT_IIR0, 0xFFFFFFFFU);
    mmio_write32(AINT_IIR1, 0xFFFFFFFFU);
    mmio_write32(AINT_IIR2, 0xFFFFFFFFU);
    for (uint32_t i = 0; i < AINT_NUM_IRQS; ++i) {
        g_handlers[i].fn = (aint_isr_t)0;
        g_handlers[i].ctx = (void *)0;
    }
}

void aint_register(uint32_t irq, aint_isr_t handler, void *ctx) {
    if (irq >= AINT_NUM_IRQS) return;
    g_handlers[irq].fn = handler;
    g_handlers[irq].ctx = ctx;
}

void aint_enable(uint32_t irq) {
    if (irq >= AINT_NUM_IRQS) return;
    uint32_t mask = 1U << (irq & 31U);
    if (irq < 32U)      mmio_write32(AINT_IEN0, mask);
    else if (irq < 64U) mmio_write32(AINT_IEN1, mask);
    else                mmio_write32(AINT_IEN2, mask);
}

void aint_disable(uint32_t irq) {
    if (irq >= AINT_NUM_IRQS) return;
    uint32_t mask = 1U << (irq & 31U);
    if (irq < 32U)      mmio_write32(AINT_IDS0, mask);
    else if (irq < 64U) mmio_write32(AINT_IDS1, mask);
    else                mmio_write32(AINT_IDS2, mask);
}

void aint_ack(uint32_t irq) {
    if (irq >= AINT_NUM_IRQS) return;
    uint32_t mask = 1U << (irq & 31U);
    if (irq < 32U)      mmio_write32(AINT_IIR0, mask);
    else if (irq < 64U) mmio_write32(AINT_IIR1, mask);
    else                mmio_write32(AINT_IIR2, mask);
}

static void dispatch_bank(uint32_t base_irq, uint32_t pending) {
    while (pending) {
        uint32_t bit = (uint32_t)__builtin_ctz(pending);
        uint32_t irq = base_irq + bit;
        pending &= ~(1U << bit);
        aint_ack(irq);
        if (g_handlers[irq].fn) {
            g_handlers[irq].fn(irq, g_handlers[irq].ctx);
        }
    }
}

void aint_irq_dispatch(void) {
    uint32_t m0 = mmio_read32(AINT_MST0);
    if (m0) dispatch_bank(0U, m0);
    uint32_t m1 = mmio_read32(AINT_MST1);
    if (m1) dispatch_bank(32U, m1);
    uint32_t m2 = mmio_read32(AINT_MST2);
    if (m2) dispatch_bank(64U, m2);
}
