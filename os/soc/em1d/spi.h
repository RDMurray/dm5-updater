#ifndef EM1D_SPI_H
#define EM1D_SPI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int spi_sbprc_read(uint8_t ch, uint8_t reg, uint8_t *out_val);
int spi_sbprc_write(uint8_t ch, uint8_t reg, uint8_t val);

#ifdef __cplusplus
}
#endif

#endif /* EM1D_SPI_H */
