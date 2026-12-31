#ifndef DM5_RB_STDLIB_H
#define DM5_RB_STDLIB_H
#include <stddef.h>
#include <stdint.h>
void *codec_malloc(size_t size);
void *codec_calloc(size_t nmemb, size_t size);
void *codec_realloc(void *ptr, size_t size);
void  codec_free(void *ptr);
void  qsort(void *base, size_t nmemb, size_t size, int (*compar)(const void *, const void *));
static inline int abs(int x) { return x < 0 ? -x : x; }
static inline long labs(long x) { return x < 0 ? -x : x; }
static inline long long llabs(long long x) { return x < 0 ? -x : x; }
#ifndef alloca
#define alloca(x) __builtin_alloca(x)
#endif
#endif
