#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

/* Freestanding minimal C runtime helpers for ARM1176 bare-metal OS. */

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else if (d > s) {
        d += n; s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    uint8_t b = (uint8_t)c;
    while (n--) *d++ = b;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    while (n--) {
        if (*pa != *pb) return (int)*pa - (int)*pb;
        ++pa; ++pb;
    }
    return 0;
}

size_t strlen(const char *s) {
    const char *p = s;
    while (*p) ++p;
    return (size_t)(p - s);
}

size_t strnlen(const char *s, size_t maxlen) {
    size_t i = 0;
    while (i < maxlen && s[i]) ++i;
    return i;
}

int strcmp(const char *a, const char *b) {
    while (*a && (*a == *b)) { ++a; ++b; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    while (n && *a && (*a == *b)) { ++a; ++b; --n; }
    return n ? ((int)(unsigned char)*a - (int)(unsigned char)*b) : 0;
}

char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; ++i) dst[i] = src[i];
    for (; i < n; ++i) dst[i] = '\0';
    return dst;
}

/* AEABI memory intrinsics emitted by clang under -ffreestanding */
void __aeabi_memcpy(void *dst, const void *src, size_t n) { memcpy(dst, src, n); }
void __aeabi_memcpy4(void *dst, const void *src, size_t n) { memcpy(dst, src, n); }
void __aeabi_memcpy8(void *dst, const void *src, size_t n) { memcpy(dst, src, n); }
void __aeabi_memmove(void *dst, const void *src, size_t n) { memmove(dst, src, n); }
void __aeabi_memmove4(void *dst, const void *src, size_t n) { memmove(dst, src, n); }
void __aeabi_memmove8(void *dst, const void *src, size_t n) { memmove(dst, src, n); }
void __aeabi_memset(void *dst, size_t n, int c) { memset(dst, c, n); }
void __aeabi_memset4(void *dst, size_t n, int c) { memset(dst, c, n); }
void __aeabi_memset8(void *dst, size_t n, int c) { memset(dst, c, n); }
void __aeabi_memclr(void *dst, size_t n) { memset(dst, 0, n); }
void __aeabi_memclr4(void *dst, size_t n) { memset(dst, 0, n); }
void __aeabi_memclr8(void *dst, size_t n) { memset(dst, 0, n); }

/* Compact embedded vsnprintf / snprintf supporting %d/%i/%u/%x/%X/%p/%s/%c/%lld/%llu/%% + width/zero-pad */
static void out_ch(char *buf, size_t cap, size_t *pos, char ch) {
    if (*pos + 1U < cap) buf[*pos] = ch;
    (*pos)++;
}

static void out_num(char *buf, size_t cap, size_t *pos, uint64_t v, unsigned base, int upper, int width, char pad, int neg) {
    static const char digits_lo[] = "0123456789abcdef";
    static const char digits_hi[] = "0123456789ABCDEF";
    const char *digits = upper ? digits_hi : digits_lo;
    char tmp[32];
    int n = 0;
    if (v == 0) {
        tmp[n++] = '0';
    } else {
        while (v > 0 && n < 31) {
            tmp[n++] = digits[v % base];
            v /= base;
        }
    }
    int total = n + (neg ? 1 : 0);
    if (pad == '0' && neg) {
        out_ch(buf, cap, pos, '-');
        neg = 0;
    }
    while (total < width) {
        out_ch(buf, cap, pos, pad);
        ++total;
    }
    if (neg) out_ch(buf, cap, pos, '-');
    while (n > 0) out_ch(buf, cap, pos, tmp[--n]);
}

int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap) {
    size_t pos = 0;
    if (!fmt) return 0;
    while (*fmt) {
        if (*fmt != '%') {
            out_ch(buf, cap, &pos, *fmt++);
            continue;
        }
        ++fmt;
        char pad = ' ';
        int width = 0;
        int is_long = 0;
        int left_align = 0;
        if (*fmt == '-') { left_align = 1; ++fmt; }
        if (*fmt == '0') { pad = '0'; ++fmt; }
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            ++fmt;
        }
        while (*fmt == 'l') { ++is_long; ++fmt; }
        if (*fmt == 'z') { ++fmt; }
        char spec = *fmt ? *fmt++ : '\0';
        switch (spec) {
        case '%': out_ch(buf, cap, &pos, '%'); break;
        case 'c': out_ch(buf, cap, &pos, (char)va_arg(ap, int)); break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int len = (int)strlen(s);
            if (!left_align) {
                for (int i = len; i < width; ++i) out_ch(buf, cap, &pos, ' ');
            }
            for (int i = 0; i < len; ++i) out_ch(buf, cap, &pos, s[i]);
            if (left_align) {
                for (int i = len; i < width; ++i) out_ch(buf, cap, &pos, ' ');
            }
            break;
        }
        case 'd':
        case 'i': {
            int64_t val = (is_long >= 2) ? va_arg(ap, int64_t) : (int64_t)va_arg(ap, int);
            int neg = val < 0;
            uint64_t uv = neg ? (0ULL - (uint64_t)val) : (uint64_t)val;
            out_num(buf, cap, &pos, uv, 10U, 0, width, pad, neg);
            break;
        }
        case 'u': {
            uint64_t uv = (is_long >= 2) ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, unsigned int);
            out_num(buf, cap, &pos, uv, 10U, 0, width, pad, 0);
            break;
        }
        case 'x':
        case 'X': {
            uint64_t uv = (is_long >= 2) ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, unsigned int);
            out_num(buf, cap, &pos, uv, 16U, spec == 'X', width, pad, 0);
            break;
        }
        case 'p': {
            uintptr_t pv = (uintptr_t)va_arg(ap, void *);
            out_ch(buf, cap, &pos, '0');
            out_ch(buf, cap, &pos, 'x');
            out_num(buf, cap, &pos, (uint64_t)pv, 16U, 0, 8, '0', 0);
            break;
        }
        default:
            out_ch(buf, cap, &pos, '%');
            if (spec) out_ch(buf, cap, &pos, spec);
            break;
        }
    }
    if (cap > 0) {
        buf[pos < cap ? pos : cap - 1U] = '\0';
    }
    return (int)pos;
}

int snprintf(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return r;
}

/* Simple integer parsing helpers for shell commands */
unsigned long strtoul(const char *s, char **endp, int base) {
    while (*s == ' ' || *s == '\t') ++s;
    if (base == 0) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
        else if (s[0] == '0') { base = 8; }
        else { base = 10; }
    } else if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
    }
    unsigned long val = 0;
    while (*s) {
        int d = -1;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (*s >= 'a' && *s <= 'f') d = 10 + (*s - 'a');
        else if (*s >= 'A' && *s <= 'F') d = 10 + (*s - 'A');
        if (d < 0 || d >= base) break;
        val = val * (unsigned long)base + (unsigned long)d;
        ++s;
    }
    if (endp) *endp = (char *)s;
    return val;
}

void abort(void) {
    for (;;) { }
}
