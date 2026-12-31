/* ThreadX ARM1176 stack builder with VFPv2 (d0-d15, FPSCR, FPEXC) frame. */

#ifdef TX_INCLUDE_USER_DEFINE_FILE
#include "tx_user.h"
#endif

    .syntax unified
    .arm
    .fpu vfp

    .set SVC_MODE,  0x13
#ifdef TX_ENABLE_FIQ_SUPPORT
    .set CPSR_MASK, 0xDF
#else
    .set CPSR_MASK, 0x9F
#endif

    .text
    .align 2
    .global _tx_thread_stack_build
    .type   _tx_thread_stack_build, %function
_tx_thread_stack_build:
    /* Frame layout (204 bytes so initial thread SP = stack_end & ~7 is 8-byte aligned!):
     *   +0   : 1 (interrupt frame type)
     *   +4   : initial CPSR (SVC mode, IRQ enabled)
     *   +8   : FPEXC (0x40000000 = EN)
     *   +12  : FPSCR (0)
     *   +16  : d0..d15 (128 bytes, zeroed)
     *   +144 : r0..r12, lr, pc (60 bytes)
     */
    ldr     r2, [r0, #16]           /* tx_thread_stack_end */
    bic     r2, r2, #7
    sub     r2, r2, #204

    mov     r3, #1
    str     r3, [r2, #0]            /* stack frame type = interrupt */

    mrs     ip, cpsr
    bic     ip, ip, #CPSR_MASK
    orr     ip, ip, #SVC_MODE
    str     ip, [r2, #4]            /* initial CPSR */

    mov     r3, #0x40000000
    str     r3, [r2, #8]            /* FPEXC = EN */
    mov     r3, #0
    str     r3, [r2, #12]           /* FPSCR = 0 */

    /* Zero d0..d15 (32 words at +16..+143) without clobbering lr. */
    add     ip, r2, #16
    mov     r3, #0
    push    {r4}
    mov     r4, #32
1:
    str     r3, [ip], #4
    subs    r4, r4, #1
    bne     1b
    pop     {r4}

    /* Now ip == r2 + 144 (r0 slot) */
    str     r3, [ip, #0]            /* r0 */
    str     r3, [ip, #4]            /* r1 */
    str     r3, [ip, #8]            /* r2 */
    str     r3, [ip, #12]           /* r3 */
    str     r3, [ip, #16]           /* r4 */
    str     r3, [ip, #20]           /* r5 */
    str     r3, [ip, #24]           /* r6 */
    str     r3, [ip, #28]           /* r7 */
    str     r3, [ip, #32]           /* r8 */
    str     r3, [ip, #36]           /* r9 */
    ldr     r3, [r0, #12]           /* tx_thread_stack_start -> r10 (sl) */
    str     r3, [ip, #40]           /* r10 */
    mov     r3, #0
    str     r3, [ip, #44]           /* r11 */
    str     r3, [ip, #48]           /* r12 */
    ldr     r3, =_tx_thread_schedule
    str     r3, [ip, #52]           /* lr */
    str     r1, [ip, #56]           /* pc = entry shell */

    str     r2, [r0, #8]            /* tx_thread_stack_ptr = r2 */
    bx      lr
