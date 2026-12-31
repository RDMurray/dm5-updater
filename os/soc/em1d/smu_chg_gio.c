#include "smu_chg_gio.h"
#include "mmio.h"

static uintptr_t gio_bank_base(uint8_t bank) {
    if (bank >= 3U) return EM1D_GIO_BASE + 0x200U;
    return EM1D_GIO_BASE + ((uintptr_t)bank * 0x40U);
}

void chg_set_pinsel(uint8_t pin, uint8_t func) {
    uintptr_t reg = EM1D_CHG_PINSEL_BASE + ((uintptr_t)(pin / 16U) * 4U);
    uint32_t shift = (uint32_t)(pin % 16U) * 2U;
    uint32_t v = mmio_read32(reg);
    v &= ~(0x3U << shift);
    v |= ((uint32_t)(func & 0x3U) << shift);
    mmio_write32(reg, v);
}

void chg_set_pull(uint8_t pin, uint8_t cfg) {
    uintptr_t reg = EM1D_CHG_PULL_BASE + ((uintptr_t)(pin / 8U) * 4U);
    uint32_t shift = (uint32_t)(pin % 8U) * 4U;
    uint32_t v = mmio_read32(reg);
    v &= ~(0xFU << shift);
    v |= ((uint32_t)(cfg & 0xFU) << shift);
    mmio_write32(reg, v);
}

void gio_set_output(uint8_t pin, bool is_output) {
    uint8_t bank = (uint8_t)(pin / 32U);
    uint32_t mask = 1U << (pin % 32U);
    uintptr_t base = gio_bank_base(bank);
    if (is_output) {
        mmio_write32(base + 0x00U, mask); /* GIO_E1: enable output */
    } else {
        mmio_write32(base + 0x04U, mask); /* GIO_E0: disable output (input) */
    }
}

void gio_write(uint8_t pin, bool high) {
    uint8_t bank = (uint8_t)(pin / 32U);
    uint8_t bit  = (uint8_t)(pin % 32U);
    uintptr_t base = gio_bank_base(bank);
    if (bit < 16U) {
        uint32_t mask = 1U << bit;
        mmio_write32(base + 0x08U, (mask << 16) | (high ? mask : 0U)); /* GIO_OL */
    } else {
        uint32_t mask = 1U << (bit - 16U);
        mmio_write32(base + 0x0CU, (mask << 16) | (high ? mask : 0U)); /* GIO_OH */
    }
}

bool gio_read(uint8_t pin) {
    uint8_t bank = (uint8_t)(pin / 32U);
    uint32_t mask = 1U << (pin % 32U);
    uintptr_t base = gio_bank_base(bank);
    return (mmio_read32(base + 0x10U) & mask) != 0U; /* GIO_I */
}

uint32_t smu_read(uint32_t off) {
    return mmio_read32(EM1D_SMU_BASE + off);
}

void smu_write(uint32_t off, uint32_t val) {
    mmio_write32(EM1D_SMU_BASE + off, val);
}
