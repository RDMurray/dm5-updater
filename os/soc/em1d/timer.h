#ifndef EM1D_TIMER_H
#define EM1D_TIMER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void     timer_init(void);
uint64_t timer_millis(void);
uint64_t timer_micros(void);
void     timer_udelay(uint32_t us);

#ifdef __cplusplus
}
#endif

#endif /* EM1D_TIMER_H */
