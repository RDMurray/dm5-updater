#include "dm5_sdk.h"

void *memset(void *dst, int c, size_t n) {
    uint8_t *p = (uint8_t *)dst;
    while (n--) {
        *p++ = (uint8_t)c;
    }
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) {
        *d++ = *s++;
    }
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else if (d > s) {
        d += n;
        s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}

/* Standard ARM EABI freestanding runtime helpers */
void __aeabi_memcpy(void *dst, const void *src, size_t n)  { memcpy(dst, src, n); }
void __aeabi_memcpy4(void *dst, const void *src, size_t n) { memcpy(dst, src, n); }
void __aeabi_memcpy8(void *dst, const void *src, size_t n) { memcpy(dst, src, n); }
void __aeabi_memmove(void *dst, const void *src, size_t n)  { memmove(dst, src, n); }
void __aeabi_memmove4(void *dst, const void *src, size_t n) { memmove(dst, src, n); }
void __aeabi_memmove8(void *dst, const void *src, size_t n) { memmove(dst, src, n); }
void __aeabi_memset(void *dst, size_t n, int c)  { memset(dst, c, n); }
void __aeabi_memset4(void *dst, size_t n, int c) { memset(dst, c, n); }
void __aeabi_memset8(void *dst, size_t n, int c) { memset(dst, c, n); }
void __aeabi_memclr(void *dst, size_t n)  { memset(dst, 0, n); }
void __aeabi_memclr4(void *dst, size_t n) { memset(dst, 0, n); }
void __aeabi_memclr8(void *dst, size_t n) { memset(dst, 0, n); }

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    while (n--) {
        if (*pa != *pb) return (int)*pa - (int)*pb;
        pa++;
        pb++;
    }
    return 0;
}

void *memchr(const void *s, int c, size_t n) {
    const uint8_t *p = (const uint8_t *)s;
    uint8_t uc = (uint8_t)c;
    while (n--) {
        if (*p == uc) return (void *)p;
        p++;
    }
    return NULL;
}

size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

int strcmp(const char *a, const char *b) {
    while (*a && (*a == *b)) {
        a++;
        b++;
    }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    while (n-- > 0) {
        if (*a != *b) return (int)(uint8_t)*a - (int)(uint8_t)*b;
        if (*a == '\0') return 0;
        a++;
        b++;
    }
    return 0;
}

char *strcpy(char *dst, const char *src) {
    char *d = dst;
    while ((*d++ = *src++) != '\0') {}
    return dst;
}

char *strncpy(char *dst, const char *src, size_t n) {
    char *d = dst;
    while (n > 0 && *src) {
        *d++ = *src++;
        n--;
    }
    while (n-- > 0) *d++ = '\0';
    return dst;
}

char *strcat(char *dst, const char *src) {
    char *d = dst;
    while (*d) d++;
    while ((*d++ = *src++) != '\0') {}
    return dst;
}

char *strchr(const char *s, int c) {
    char ch = (char)c;
    while (*s) {
        if (*s == ch) return (char *)s;
        s++;
    }
    return (ch == '\0') ? (char *)s : NULL;
}

char *strrchr(const char *s, int c) {
    char ch = (char)c;
    const char *last = NULL;
    while (*s) {
        if (*s == ch) last = s;
        s++;
    }
    return (ch == '\0') ? (char *)s : (char *)last;
}

void qsort(void *base, size_t nmemb, size_t size, int (*compar)(const void *, const void *)) {
    /* Simple in-place shell sort: O(n log^2 n), zero recursion, zero heap, tiny stack */
    uint8_t *arr = (uint8_t *)base;
    if (!arr || nmemb < 2 || size == 0 || !compar) return;
    for (size_t gap = nmemb / 2; gap > 0; gap /= 2) {
        for (size_t i = gap; i < nmemb; i++) {
            for (size_t j = i; j >= gap; j -= gap) {
                uint8_t *a = arr + (j - gap) * size;
                uint8_t *b = arr + j * size;
                if (compar(a, b) <= 0) break;
                for (size_t k = 0; k < size; k++) {
                    uint8_t tmp = a[k];
                    a[k] = b[k];
                    b[k] = tmp;
                }
            }
        }
    }
}

uint32_t __aeabi_uidiv(uint32_t n, uint32_t d) {
    if (d == 0) return 0;
    uint32_t q = 0, r = 0;
    for (int i = 31; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) {
            r -= d;
            q |= (1u << i);
        }
    }
    return q;
}

uint64_t __aeabi_uidivmod(uint32_t n, uint32_t d) {
    if (d == 0) return 0;
    uint32_t q = 0, r = 0;
    for (int i = 31; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) {
            r -= d;
            q |= (1u << i);
        }
    }
    return ((uint64_t)r << 32) | (uint64_t)q;
}

int32_t __aeabi_idiv(int32_t n, int32_t d) {
    if (d == 0) return 0;
    int neg = ((n < 0) ^ (d < 0));
    uint32_t un = (n < 0) ? (uint32_t)(-n) : (uint32_t)n;
    uint32_t ud = (d < 0) ? (uint32_t)(-d) : (uint32_t)d;
    uint32_t q = __aeabi_uidiv(un, ud);
    return neg ? -(int32_t)q : (int32_t)q;
}

int64_t __aeabi_idivmod(int32_t n, int32_t d) {
    if (d == 0) return 0;
    int neg_q = ((n < 0) ^ (d < 0));
    int neg_r = (n < 0);
    uint32_t un = (n < 0) ? (uint32_t)(-n) : (uint32_t)n;
    uint32_t ud = (d < 0) ? (uint32_t)(-d) : (uint32_t)d;
    uint64_t qr = __aeabi_uidivmod(un, ud);
    int32_t q = neg_q ? -(int32_t)(uint32_t)qr : (int32_t)(uint32_t)qr;
    int32_t r = neg_r ? -(int32_t)(uint32_t)(qr >> 32) : (int32_t)(uint32_t)(qr >> 32);
    return ((int64_t)(uint32_t)r << 32) | (int64_t)(uint32_t)q;
}

/* 64-bit ARM EABI division/modulo & shifts (AAPCS returns {q, r} in {r0:r1, r2:r3}) */
__attribute__((used))
static void udivmod64_helper(uint64_t n, uint64_t d, uint64_t *out_q, uint64_t *out_r) {
    if (d == 0) { *out_q = 0; *out_r = 0; return; }
    uint64_t q = 0, r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1ull);
        if (r >= d) {
            r -= d;
            q |= (1ull << i);
        }
    }
    *out_q = q;
    *out_r = r;
}

__attribute__((naked))
void __aeabi_uldivmod(void) {
    /* r0:r1 = n, r2:r3 = d -> returns q in r0:r1, r in r2:r3 */
    __asm__ volatile (
        "push {r4, lr}\n"
        "sub sp, sp, #16\n"
        "add r4, sp, #8\n"
        "str r4, [sp, #-4]!\n"
        "add r4, sp, #4\n"
        "str r4, [sp, #-4]!\n"
        "bl udivmod64_helper\n"
        "add sp, sp, #8\n"
        "ldmia sp, {r0, r1, r2, r3}\n"
        "add sp, sp, #16\n"
        "pop {r4, pc}\n"
    );
}

__attribute__((used))
static void sdivmod64_helper(int64_t n, int64_t d, int64_t *out_q, int64_t *out_r) {
    if (d == 0) { *out_q = 0; *out_r = 0; return; }
    int neg_q = ((n < 0) ^ (d < 0));
    int neg_r = (n < 0);
    uint64_t un = (n < 0) ? (uint64_t)(-(uint64_t)n) : (uint64_t)n;
    uint64_t ud = (d < 0) ? (uint64_t)(-(uint64_t)d) : (uint64_t)d;
    uint64_t q, r;
    udivmod64_helper(un, ud, &q, &r);
    *out_q = neg_q ? -(int64_t)q : (int64_t)q;
    *out_r = neg_r ? -(int64_t)r : (int64_t)r;
}

__attribute__((naked))
void __aeabi_ldivmod(void) {
    __asm__ volatile (
        "push {r4, lr}\n"
        "sub sp, sp, #16\n"
        "add r4, sp, #8\n"
        "str r4, [sp, #-4]!\n"
        "add r4, sp, #4\n"
        "str r4, [sp, #-4]!\n"
        "bl sdivmod64_helper\n"
        "add sp, sp, #8\n"
        "ldmia sp, {r0, r1, r2, r3}\n"
        "add sp, sp, #16\n"
        "pop {r4, pc}\n"
    );
}

uint64_t __aeabi_llsl(uint64_t v, int shift) {
    uint32_t lo = (uint32_t)v;
    uint32_t hi = (uint32_t)(v >> 32);
    if (shift <= 0) return v;
    if (shift >= 64) return 0;
    if (shift >= 32) {
        hi = lo << (shift - 32);
        lo = 0;
    } else {
        hi = (hi << shift) | (lo >> (32 - shift));
        lo = lo << shift;
    }
    return ((uint64_t)hi << 32) | lo;
}

uint64_t __aeabi_llsr(uint64_t v, int shift) {
    uint32_t lo = (uint32_t)v;
    uint32_t hi = (uint32_t)(v >> 32);
    if (shift <= 0) return v;
    if (shift >= 64) return 0;
    if (shift >= 32) {
        lo = hi >> (shift - 32);
        hi = 0;
    } else {
        lo = (lo >> shift) | (hi << (32 - shift));
        hi = hi >> shift;
    }
    return ((uint64_t)hi << 32) | lo;
}

int64_t __aeabi_lasr(int64_t v, int shift) {
    uint32_t lo = (uint32_t)(uint64_t)v;
    int32_t  hi = (int32_t)((uint64_t)v >> 32);
    if (shift <= 0) return v;
    if (shift >= 64) return (hi < 0) ? -1ll : 0ll;
    if (shift >= 32) {
        lo = (uint32_t)(hi >> (shift - 32));
        hi = (hi < 0) ? -1 : 0;
    } else {
        lo = (lo >> shift) | ((uint32_t)hi << (32 - shift));
        hi = hi >> shift;
    }
    return (int64_t)(((uint64_t)(uint32_t)hi << 32) | lo);
}

void *dm5_memset(void *dst, int c, size_t n) {
    return memset(dst, c, n);
}

void *dm5_memcpy(void *dst, const void *src, size_t n) {
    return memcpy(dst, src, n);
}

size_t dm5_strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

int dm5_strcmp(const char *a, const char *b) {
    while (*a && (*a == *b)) {
        a++;
        b++;
    }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

static char to_lower_ascii(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static uint16_t to_lower_u16(uint16_t c) {
    if (c >= 'A' && c <= 'Z') return (uint16_t)(c + ('a' - 'A'));
    return c;
}

int dm5_strcasecmp(const char *a, const char *b) {
    while (*a && to_lower_ascii(*a) == to_lower_ascii(*b)) {
        a++;
        b++;
    }
    return (int)(uint8_t)to_lower_ascii(*a) - (int)(uint8_t)to_lower_ascii(*b);
}

size_t dm5_utf16_len(const uint16_t *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

size_t dm5_ascii_to_utf16(uint16_t *dst, size_t max_chars, const char *src) {
    size_t i = 0;
    if (max_chars == 0) return 0;
    while (src[i] && i + 1 < max_chars) {
        dst[i] = (uint16_t)(uint8_t)src[i];
        i++;
    }
    dst[i] = 0;
    return i;
}

size_t dm5_utf16_to_ascii(char *dst, size_t max_bytes, const uint16_t *src) {
    size_t i = 0;
    if (max_bytes == 0) return 0;
    while (src[i] && i + 1 < max_bytes) {
        uint16_t ch = src[i];
        dst[i] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '?';
        i++;
    }
    dst[i] = '\0';
    return i;
}

void dm5_utf16_copy(uint16_t *dst, size_t max_chars, const uint16_t *src) {
    size_t i = 0;
    if (max_chars == 0) return;
    while (src[i] && i + 1 < max_chars) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

void dm5_utf16_append(uint16_t *dst, size_t max_chars, const uint16_t *src) {
    size_t len = dm5_utf16_len(dst);
    size_t i = 0;
    while (src[i] && len + 1 < max_chars) {
        dst[len++] = src[i++];
    }
    if (len < max_chars) dst[len] = 0;
}

void dm5_utf16_append_ascii(uint16_t *dst, size_t max_chars, const char *src) {
    size_t len = dm5_utf16_len(dst);
    size_t i = 0;
    while (src[i] && len + 1 < max_chars) {
        dst[len++] = (uint16_t)(uint8_t)src[i++];
    }
    if (len < max_chars) dst[len] = 0;
}

int dm5_utf16_cmp(const uint16_t *a, const uint16_t *b) {
    while (*a && (*a == *b)) {
        a++;
        b++;
    }
    return (int)*a - (int)*b;
}

int dm5_utf16_casecmp(const uint16_t *a, const uint16_t *b) {
    while (*a && to_lower_u16(*a) == to_lower_u16(*b)) {
        a++;
        b++;
    }
    return (int)to_lower_u16(*a) - (int)to_lower_u16(*b);
}

void dm5_path_slashes_to_backslashes(uint16_t *path_w) {
    for (size_t i = 0; path_w[i] != 0; i++) {
        if (path_w[i] == '/') {
            path_w[i] = '\\';
        }
    }
}

uint64_t dm5_udiv64(uint64_t n, uint64_t d) {
    if (d == 0) return 0;
    uint64_t q = 0, r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1ull);
        if (r >= d) {
            r -= d;
            q |= (1ull << i);
        }
    }
    return q;
}

void dm5_set_led(uint32_t pin, int on) {
    if (pin >= 16u) return;
    *DM5_GIO0_E1_ADDR = (1u << pin);
    uint32_t mask = (1u << (pin + 16u));
    *DM5_GIO0_OL_ADDR = on ? (mask | (1u << pin)) : mask;
}

void dm5_log(const char *s) {
    update_log_printf(s);
}

void dm5_log_line(const char *s) {
    update_log_printf(s);
    update_log_printf("\r\n");
}

void abort(void);
void abort(void) {
    dm5_log_line("overlay: abort()");
    for (;;) {
        tk_dly_tsk(1000);
    }
}
