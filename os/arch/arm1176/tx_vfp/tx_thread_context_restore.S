/* ThreadX ARM1176 interrupt context restore with VFPv2 (d0-d15, FPSCR, FPEXC) save. */

#ifdef TX_INCLUDE_USER_DEFINE_FILE
#include "tx_user.h"
#endif

    .syntax unified
    .arm
    .fpu vfp

#ifdef TX_ENABLE_FIQ_SUPPORT
    .set SVC_MODE, 0xD3
    .set IRQ_MODE, 0xD2
#else
    .set SVC_MODE, 0x93
    .set IRQ_MODE, 0x92
#endif

    .global _tx_thread_system_state
    .global _tx_thread_current_ptr
    .global _tx_thread_execute_ptr
    .global _tx_timer_time_slice
    .global _tx_thread_schedule
    .global _tx_thread_preempt_disable

    .text
    .align 2
    .global _tx_thread_context_restore
    .type   _tx_thread_context_restore, %function
_tx_thread_context_restore:
    mov     r0, #IRQ_MODE
    msr     cpsr_c, r0

    ldr     r3, =_tx_thread_system_state
    ldr     r2, [r3]
    sub     r2, r2, #1
    str     r2, [r3]
    cmp     r2, #0
    beq     __tx_thread_not_nested_restore

    /* Nested IRQ: return immediately without touching thread context. */
    ldmia   sp!, {r0, r10, r12, lr}
    msr     spsr_cxsf, r0
    ldmia   sp!, {r0-r3}
    movs    pc, lr

__tx_thread_not_nested_restore:
    ldr     r1, =_tx_thread_current_ptr
    ldr     r0, [r1]
    cmp     r0, #0
    beq     __tx_thread_idle_system_restore

    ldr     r3, =_tx_thread_preempt_disable
    ldr     r2, [r3]
    cmp     r2, #0
    bne     __tx_thread_no_preempt_restore

    ldr     r3, =_tx_thread_execute_ptr
    ldr     r2, [r3]
    cmp     r0, r2
    bne     __tx_thread_preempt_restore

__tx_thread_no_preempt_restore:
    ldmia   sp!, {r0, r10, r12, lr}
    msr     spsr_cxsf, r0
    ldmia   sp!, {r0-r3}
    movs    pc, lr

__tx_thread_preempt_restore:
    ldmia   sp!, {r3, r10, r12, lr}
    mov     r1, lr                  /* point of interrupt */
    mov     r2, #SVC_MODE
    msr     cpsr_c, r2
    str     r1, [sp, #-4]!          /* save pc */
    stmdb   sp!, {r4-r12, lr}       /* save r4-r12, lr */
    mov     r4, r3                  /* save SPSR */
    mov     r2, #IRQ_MODE
    msr     cpsr_c, r2
    ldmia   sp!, {r0-r3}            /* recover r0-r3 from IRQ stack */
    mov     r5, #SVC_MODE
    msr     cpsr_c, r5
    stmdb   sp!, {r0-r3}            /* save r0-r3 on thread SVC stack */

    /* Save VFPv2 state (ensure EN while storing d0-d15). */
    fmrx    r5, fpexc
    orr     r6, r5, #0x40000000
    fmxr    fpexc, r6
    fmrx    r6, fpscr
    vstmdb  sp!, {d0-d15}
    stmdb   sp!, {r5, r6}

    /* Save frame type = 1 (interrupt) and SPSR. */
    mov     r3, #1
    stmdb   sp!, {r3, r4}

    ldr     r1, =_tx_thread_current_ptr
    ldr     r0, [r1]
    str     sp, [r0, #8]            /* tx_thread_stack_ptr = sp */

    ldr     r3, =_tx_timer_time_slice
    ldr     r2, [r3]
    cmp     r2, #0
    beq     1f
    str     r2, [r0, #24]
    mov     r2, #0
    str     r2, [r3]
1:
    mov     r0, #0
    str     r0, [r1]
    b       _tx_thread_schedule

__tx_thread_idle_system_restore:
    mov     r0, #SVC_MODE
    msr     cpsr_c, r0
    b       _tx_thread_schedule
