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
void __aeabi_memset(void *dst, size_t n, int c)  { memset(dst, c, n); }
void __aeabi_memset4(void *dst, size_t n, int c) { memset(dst, c, n); }
void __aeabi_memclr(void *dst, size_t n)  { memset(dst, 0, n); }
void __aeabi_memclr4(void *dst, size_t n) { memset(dst, 0, n); }
void __aeabi_memclr8(void *dst, size_t n) { memset(dst, 0, n); }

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
