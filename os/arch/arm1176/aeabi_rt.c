#include <stdint.h>

/* Freestanding ARM EABI integer division/modulo helpers for LLVM Clang without libgcc. */

typedef struct { uint64_t quot; uint64_t rem; } udiv64_res_t;
typedef struct { int64_t quot; int64_t rem; } div64_res_t;

static uint32_t udivmod32(uint32_t n, uint32_t d, uint32_t *rem_out) {
    if (d == 0U) {
        if (rem_out) *rem_out = 0U;
        return 0U;
    }
    uint32_t q = 0U;
    uint32_t r = 0U;
    for (int i = 31; i >= 0; --i) {
        r = (r << 1) | ((n >> i) & 1U);
        if (r >= d) {
            r -= d;
            q |= (1U << i);
        }
    }
    if (rem_out) *rem_out = r;
    return q;
}

static udiv64_res_t udivmod64(uint64_t n, uint64_t d) {
    udiv64_res_t res = {0, 0};
    if (d == 0U) return res;
    if (n < d) {
        res.rem = n;
        return res;
    }
    if ((n >> 32) == 0U && (d >> 32) == 0U) {
        uint32_t rem32 = 0U;
        res.quot = udivmod32((uint32_t)n, (uint32_t)d, &rem32);
        res.rem = rem32;
        return res;
    }
    uint64_t q = 0U;
    uint64_t r = 0U;
    for (int i = 63; i >= 0; --i) {
        r = (r << 1) | ((n >> i) & 1ULL);
        if (r >= d) {
            r -= d;
            q |= (1ULL << i);
        }
    }
    res.quot = q;
    res.rem = r;
    return res;
}

uint32_t __aeabi_uidiv(uint32_t n, uint32_t d) {
    return udivmod32(n, d, (uint32_t *)0);
}

int32_t __aeabi_idiv(int32_t n, int32_t d) {
    int neg = 0;
    uint32_t un = (uint32_t)n;
    uint32_t ud = (uint32_t)d;
    if (n < 0) { un = 0U - un; neg = !neg; }
    if (d < 0) { ud = 0U - ud; neg = !neg; }
    uint32_t q = udivmod32(un, ud, (uint32_t *)0);
    return neg ? -(int32_t)q : (int32_t)q;
}

/* ARM EABI returns {quot, rem} in {r0, r1} via uint64_t / int64_t return convention. */
uint64_t __aeabi_uidivmod(uint32_t n, uint32_t d) {
    uint32_t rem = 0U;
    uint32_t q = udivmod32(n, d, &rem);
    return ((uint64_t)rem << 32) | q;
}

int64_t __aeabi_idivmod(int32_t n, int32_t d) {
    int neg_q = (n ^ d) < 0;
    int neg_r = n < 0;
    uint32_t un = n < 0 ? (0U - (uint32_t)n) : (uint32_t)n;
    uint32_t ud = d < 0 ? (0U - (uint32_t)d) : (uint32_t)d;
    uint32_t rem = 0U;
    uint32_t q = udivmod32(un, ud, &rem);
    int32_t sq = neg_q ? -(int32_t)q : (int32_t)q;
    int32_t sr = neg_r ? -(int32_t)rem : (int32_t)rem;
    return (int64_t)(((uint64_t)(uint32_t)sr << 32) | (uint32_t)sq);
}

/* ARM EABI __aeabi_uldivmod / __aeabi_ldivmod MUST return {quot (r0:r1), rem (r2:r3)}
 * directly in registers (__value_in_regs), NOT via a hidden sret pointer.
 */
void __aeabi_uldivmod_impl(uint64_t n, uint64_t d, udiv64_res_t *out) {
    *out = udivmod64(n, d);
}

void __aeabi_ldivmod_impl(int64_t n, int64_t d, div64_res_t *out) {
    int neg_q = (n ^ d) < 0;
    int neg_r = n < 0;
    uint64_t un = n < 0 ? (0ULL - (uint64_t)n) : (uint64_t)n;
    uint64_t ud = d < 0 ? (0ULL - (uint64_t)d) : (uint64_t)d;
    udiv64_res_t u = udivmod64(un, ud);
    out->quot = neg_q ? -(int64_t)u.quot : (int64_t)u.quot;
    out->rem = neg_r ? -(int64_t)u.rem : (int64_t)u.rem;
}

__asm__(
    ".syntax unified\n"
    ".arm\n"
    ".global __aeabi_uldivmod\n"
    ".type __aeabi_uldivmod, %function\n"
    "__aeabi_uldivmod:\n"
    "    push {lr}\n"
    "    sub sp, sp, #28\n"
    "    add ip, sp, #8\n"
    "    str ip, [sp, #0]\n"
    "    bl __aeabi_uldivmod_impl\n"
    "    add ip, sp, #8\n"
    "    ldm ip, {r0, r1, r2, r3}\n"
    "    add sp, sp, #28\n"
    "    pop {pc}\n"
    ".global __aeabi_ldivmod\n"
    ".type __aeabi_ldivmod, %function\n"
    "__aeabi_ldivmod:\n"
    "    push {lr}\n"
    "    sub sp, sp, #28\n"
    "    add ip, sp, #8\n"
    "    str ip, [sp, #0]\n"
    "    bl __aeabi_ldivmod_impl\n"
    "    add ip, sp, #8\n"
    "    ldm ip, {r0, r1, r2, r3}\n"
    "    add sp, sp, #28\n"
    "    pop {pc}\n"
);

void __aeabi_unwind_cpp_pr0(void) {}
void __aeabi_unwind_cpp_pr1(void) {}
void __aeabi_unwind_cpp_pr2(void) {}
void __cxa_pure_virtual(void) {
    for (;;) { }
}
int __cxa_atexit(void (*func)(void *), void *arg, void *dso_handle) {
    (void)func; (void)arg; (void)dso_handle;
    return 0;
}
void *__dso_handle = (void *)0;
