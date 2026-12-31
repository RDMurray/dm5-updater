#ifndef EM1D_FREESTANDING_STDLIB_H
#define EM1D_FREESTANDING_STDLIB_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void abort(void);
unsigned long strtoul(const char *s, char **endp, int base);

#ifdef __cplusplus
}
#endif

#endif
