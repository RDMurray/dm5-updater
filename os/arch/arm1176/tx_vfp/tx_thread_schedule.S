/* ThreadX ARM1176 scheduler with VFPv2 (d0-d15, FPSCR, FPEXC) restore and idle WFI. */

#ifdef TX_INCLUDE_USER_DEFINE_FILE
#include "tx_user.h"
#endif

    .syntax unified
    .arm
    .fpu vfp

#ifdef TX_ENABLE_FIQ_SUPPORT
    .set ENABLE_INTS, 0xC0
#else
    .set ENABLE_INTS, 0x80
#endif

    .global _tx_thread_execute_ptr
    .global _tx_thread_current_ptr
    .global _tx_timer_time_slice

    .text
    .align 2
    .global _tx_thread_schedule
    .type   _tx_thread_schedule, %function
_tx_thread_schedule:
    mrs     r2, cpsr
    bic     r0, r2, #ENABLE_INTS
    msr     cpsr_cxsf, r0           /* Enable interrupts while waiting */

    ldr     r1, =_tx_thread_execute_ptr

__tx_thread_schedule_loop:
    ldr     r0, [r1]
    cmp     r0, #0
    bne     __tx_thread_ready
#ifdef EM1D_ENABLE_IDLE_WFI
    mov     r3, #0
    mcr     p15, 0, r3, c7, c0, 4   /* Wait For Interrupt */
#endif
    b       __tx_thread_schedule_loop

__tx_thread_ready:
    msr     cpsr_cxsf, r2           /* Disable interrupts */

    ldr     r1, =_tx_thread_current_ptr
    str     r0, [r1]

    ldr     r2, [r0, #4]            /* run_count++ */
    ldr     r3, [r0, #24]           /* time_slice */
    add     r2, r2, #1
    str     r2, [r0, #4]

    ldr     r2, =_tx_timer_time_slice
    ldr     sp, [r0, #8]            /* Switch to thread stack */
    str     r3, [r2]

    /* Restore stack type (r0), saved CPSR (r1), FPEXC (r2), FPSCR (r3), d0-d15. */
    ldmia   sp!, {r0, r1}
    ldmia   sp!, {r2, r3}
    orr     r12, r2, #0x40000000
    fmxr    fpexc, r12
    fmxr    fpscr, r3
    vldmia  sp!, {d0-d15}
    fmxr    fpexc, r2

    cmp     r0, #0
    beq     __tx_sync_restore

    msr     spsr_cxsf, r1
    ldmia   sp!, {r0-r12, lr, pc}^

__tx_sync_restore:
    ldmia   sp!, {r3, r4-r11, lr}
    msr     cpsr_cxsf, r1
    bx      lr
