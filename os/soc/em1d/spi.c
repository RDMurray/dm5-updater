#include "spi.h"
#include "mmio.h"

#define SPI_STAT 0x08U
#define SPI_TX   0x10U
#define SPI_RX   0x14U

static uintptr_t spi_base(uint8_t ch) {
    return (ch == 1U) ? EM1D_SPI1_BASE : EM1D_SPI0_BASE;
}

static int spi_wait_ready(uintptr_t base, uint32_t mask) {
    for (uint32_t i = 0; i < 100000U; ++i) {
        uint32_t st = mmio_read32(base + SPI_STAT);
        if ((st & mask) == mask && (st & 1U) == 0U) {
            return 0;
        }
    }
    return -1;
}

int spi_sbprc_read(uint8_t ch, uint8_t reg, uint8_t *out_val) {
    if (!out_val) return -1;
    uintptr_t base = spi_base(ch);
    if (spi_wait_ready(base, 0x0040U) != 0) return -1;
    uint32_t frame = (((uint32_t)(reg & 0x7FU)) << 9) | 0x0100U;
    mmio_write32(base + SPI_TX, frame);
    if (spi_wait_ready(base, 0x8000U) != 0) return -2;
    *out_val = (uint8_t)(mmio_read32(base + SPI_RX) & 0xFFU);
    return 0;
}

int spi_sbprc_write(uint8_t ch, uint8_t reg, uint8_t val) {
    uintptr_t base = spi_base(ch);
    if (spi_wait_ready(base, 0x0040U) != 0) return -1;
    uint32_t frame = (((uint32_t)(reg & 0x7FU)) << 9) | (uint32_t)val;
    mmio_write32(base + SPI_TX, frame);
    if (spi_wait_ready(base, 0x8000U) != 0) return -2;
    return 0;
}
