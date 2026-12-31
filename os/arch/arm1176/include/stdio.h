#ifndef EM1D_FREESTANDING_STDIO_H
#define EM1D_FREESTANDING_STDIO_H

#include <stdarg.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap);
int snprintf(char *buf, size_t cap, const char *fmt, ...);

#ifdef __cplusplus
}
#endif

#endif
