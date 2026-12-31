/* ThreadX ARM1176 synchronous return with VFPv2 (d0-d15, FPSCR, FPEXC) save. */

#ifdef TX_INCLUDE_USER_DEFINE_FILE
#include "tx_user.h"
#endif

    .syntax unified
    .arm
    .fpu vfp

#ifdef TX_ENABLE_FIQ_SUPPORT
    .set DISABLE_INTS, 0xC0
#else
    .set DISABLE_INTS, 0x80
#endif

    .global _tx_thread_current_ptr
    .global _tx_timer_time_slice
    .global _tx_thread_schedule

    .text
    .align 2
    .global _tx_thread_system_return
    .type   _tx_thread_system_return, %function
_tx_thread_system_return:
    /* Push r3 (8-byte alignment pad) + callee-saved r4-r11, lr. */
    stmdb   sp!, {r3, r4-r11, lr}

    /* Save VFPv2 state (ensure EN is preserved). */
    fmrx    r2, fpexc
    orr     r3, r2, #0x40000000
    fmxr    fpexc, r3
    fmrx    r3, fpscr
    vstmdb  sp!, {d0-d15}
    stmdb   sp!, {r2, r3}

    /* Push frame type = 0 (sync) and current CPSR. */
    mov     r0, #0
    mrs     r1, cpsr
    stmdb   sp!, {r0, r1}

    /* Mask interrupts. */
    orr     r2, r1, #DISABLE_INTS
    msr     cpsr_cxsf, r2

    ldr     r3, =_tx_thread_current_ptr
    ldr     r0, [r3]
    ldr     r2, =_tx_timer_time_slice
    ldr     r1, [r2]

    str     sp, [r0, #8]            /* tx_thread_stack_ptr = sp */

    mov     r4, #0
    cmp     r1, #0
    beq     1f
    str     r4, [r2]                /* _tx_timer_time_slice = 0 */
    str     r1, [r0, #24]           /* tx_thread_time_slice = old */
1:
    str     r4, [r3]                /* _tx_thread_current_ptr = NULL */
    b       _tx_thread_schedule
