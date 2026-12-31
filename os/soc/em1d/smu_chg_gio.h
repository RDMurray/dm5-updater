#ifndef EM1D_SMU_CHG_GIO_H
#define EM1D_SMU_CHG_GIO_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* CHG pinmux (2 bits/pin, 0 = GPIO) and pull/input-enable (4 bits/pin, bit 2 = IE, bit 0 = pull-up) */
void chg_set_pinsel(uint8_t pin, uint8_t func);
void chg_set_pull(uint8_t pin, uint8_t cfg);

/* GIO 4-bank (0..127) control */
void gio_set_output(uint8_t pin, bool is_output);
void gio_write(uint8_t pin, bool high);
bool gio_read(uint8_t pin);

/* SMU helpers */
uint32_t smu_read(uint32_t off);
void     smu_write(uint32_t off, uint32_t val);

#ifdef __cplusplus
}
#endif

#endif /* EM1D_SMU_CHG_GIO_H */
