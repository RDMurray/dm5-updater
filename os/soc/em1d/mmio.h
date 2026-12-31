#ifndef EM1D_MMIO_H
#define EM1D_MMIO_H

#include <stdint.h>

#define EM1D_SDRAM_BASE      0x30000000U
#define EM1D_SDRAM_DMA_BASE  0x33800000U

#define EM1D_IMC_BASE        0x40260000U
#define EM1D_LCDC_BASE       0x40270000U

#define EM1D_UART0_BASE      0x50000000U
#define EM1D_SDHI0_BASE      0x50050000U
#define EM1D_SDHI1_BASE      0x50090000U

#define EM1D_TI0_BASE        0xC0000000U
#define EM1D_AINT_BASE       0xC0020000U
#define EM1D_GIO_BASE        0xC0050000U
#define EM1D_PWM_BL_BASE     0xC0101000U
#define EM1D_SMU_BASE        0xC0110000U
#define EM1D_SPI0_BASE       0xC0120000U
#define EM1D_SPI1_BASE       0xC0130000U
#define EM1D_CHG_PINSEL_BASE 0xC0140200U
#define EM1D_CHG_PULL_BASE   0xC0140300U

/* USB 2.0 Function Controller (nbu2ss / emxx_udc).
 * Note: configurable base & IRQ — Phase 0 verified 0xCC010000 is mapped Device
 * in both DM-5 and LS-100 L1 page tables; stock binary also uses 0xCC01E200 for
 * secondary IRQ control, so physical hardware bring-up may override this base/IRQ.
 */
#ifndef EM1D_USB_UDC_BASE
#define EM1D_USB_UDC_BASE    0xCC010000U
#endif
#ifndef EM1D_IRQ_USB_UDC
#define EM1D_IRQ_USB_UDC     16U
#endif

/* Verified AINT IRQ numbers (0..95) */
#define EM1D_IRQ_SDHI0       5U
#define EM1D_IRQ_UART0       8U
#define EM1D_IRQ_PCM0        14U
#define EM1D_IRQ_LCDC        20U
#define EM1D_IRQ_SDHI1       29U
#define EM1D_IRQ_GIO         50U
#define EM1D_IRQ_TI0         54U

static inline uint32_t mmio_read32(uintptr_t addr) {
    return *(volatile uint32_t *)addr;
}

static inline void mmio_write32(uintptr_t addr, uint32_t val) {
    *(volatile uint32_t *)addr = val;
}

static inline void mmio_set32(uintptr_t addr, uint32_t bits) {
    mmio_write32(addr, mmio_read32(addr) | bits);
}

static inline void mmio_clr32(uintptr_t addr, uint32_t bits) {
    mmio_write32(addr, mmio_read32(addr) & ~bits);
}

#endif /* EM1D_MMIO_H */
