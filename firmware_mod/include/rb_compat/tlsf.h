#ifndef DM5_RB_TLSF_H
#define DM5_RB_TLSF_H
#include <stddef.h>
void  rb_tlsf_init_pool(size_t sz, void *mem);
void  rb_tlsf_destroy(void *mem);
void *rb_tlsf_malloc(size_t sz);
void *rb_tlsf_calloc(size_t n, size_t sz);
void *rb_tlsf_realloc(void *p, size_t sz);
void  rb_tlsf_free(void *p);

#define init_memory_pool(sz, mem) rb_tlsf_init_pool((sz), (mem))
#define destroy_memory_pool(mem)  rb_tlsf_destroy((mem))
#define tlsf_malloc(sz)           rb_tlsf_malloc((sz))
#define tlsf_calloc(n, sz)        rb_tlsf_calloc((n), (sz))
#define tlsf_realloc(p, sz)       rb_tlsf_realloc((p), (sz))
#define tlsf_free(p)              rb_tlsf_free((p))
#endif
