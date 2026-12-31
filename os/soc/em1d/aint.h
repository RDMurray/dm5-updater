#ifndef EM1D_AINT_H
#define EM1D_AINT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*aint_isr_t)(uint32_t irq, void *ctx);

void aint_init(void);
void aint_register(uint32_t irq, aint_isr_t handler, void *ctx);
void aint_enable(uint32_t irq);
void aint_disable(uint32_t irq);
void aint_ack(uint32_t irq);
void aint_irq_dispatch(void);

#ifdef __cplusplus
}
#endif

#endif /* EM1D_AINT_H */
