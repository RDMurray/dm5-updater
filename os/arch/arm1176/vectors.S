/* ARM1176JZF-S exception vectors, reset startup, LS-100 fast-boot trampoline,
 * VFPv2 enable, MMU/cache bring-up, and ThreadX IRQ glue.
 */

    .syntax unified
    .arm

    .set MODE_UND, 0x1B
    .set MODE_ABT, 0x17
    .set MODE_IRQ, 0x12
    .set MODE_FIQ, 0x11
    .set MODE_SVC, 0x13
    .set I_BIT,    0x80
    .set F_BIT,    0x40

    .section .vectors, "ax"
    .align 5
    .global _vectors_start
    .global _start
_vectors_start:
    ldr pc, vec_reset
    ldr pc, vec_und
    ldr pc, vec_swi
    ldr pc, vec_pabt
    ldr pc, vec_dabt
    ldr pc, vec_rsvd
    ldr pc, vec_irq
    ldr pc, vec_fiq

vec_reset: .word _start
vec_und:   .word _exc_und
vec_swi:   .word _exc_swi
vec_pabt:  .word _exc_pabt
vec_dabt:  .word _exc_dabt
vec_rsvd:  .word _exc_rsvd
vec_irq:   .word _exc_irq
vec_fiq:   .word _exc_fiq

/* Pad up to offset 0xCC where QEMU olympus-ls100 fast-boot (-kernel) enters. */
    .org 0xCC
    b _start

    .text
    .align 2
    .type _start, %function
_start:
    /* Ensure SVC mode with IRQ and FIQ masked. */
    msr cpsr_c, #(MODE_SVC | I_BIT | F_BIT)

    /* Disable MMU, D-cache, I-cache, high vectors during early setup. */
    mrc p15, 0, r0, c1, c0, 0
    bic r0, r0, #0x00000001     /* M: MMU off */
    bic r0, r0, #0x00000004     /* C: D-cache off */
    bic r0, r0, #0x00001000     /* I: I-cache off */
    bic r0, r0, #0x00002000     /* V: low vectors while configuring */
    bic r0, r0, #0x00000800     /* Z: branch predictor off until MMU on */
    mcr p15, 0, r0, c1, c0, 0

    /* Invalidate I-cache, D-cache, and unified TLB. */
    mov r0, #0
    mcr p15, 0, r0, c7, c7, 0
    mcr p15, 0, r0, c8, c7, 0
    mcr p15, 0, r0, c7, c10, 4  /* DSB */
    mcr p15, 0, r0, c7, c5, 4   /* ISB */

    /* Configure exception mode stacks. */
    msr cpsr_c, #(MODE_UND | I_BIT | F_BIT)
    ldr sp, =__und_stack_top
    bic sp, sp, #7

    msr cpsr_c, #(MODE_ABT | I_BIT | F_BIT)
    ldr sp, =__abt_stack_top
    bic sp, sp, #7

    msr cpsr_c, #(MODE_FIQ | I_BIT | F_BIT)
    ldr sp, =__fiq_stack_top
    bic sp, sp, #7

    msr cpsr_c, #(MODE_IRQ | I_BIT | F_BIT)
    ldr sp, =__irq_stack_top
    bic sp, sp, #7

    msr cpsr_c, #(MODE_SVC | I_BIT | F_BIT)
    ldr sp, =__svc_stack_top
    bic sp, sp, #7

    /* Enable VFPv2 coprocessors CP10/CP11 full access and FPEXC.EN. */
    mrc p15, 0, r0, c1, c0, 2
    orr r0, r0, #(0xF << 20)
    mcr p15, 0, r0, c1, c0, 2
    mov r0, #0
    mcr p15, 0, r0, c7, c5, 4   /* ISB */
    mov r0, #0x40000000
    fmxr fpexc, r0

    /* Zero .bss section. */
    ldr r0, =__bss_start
    ldr r1, =__bss_end
    mov r2, #0
1:
    cmp r0, r1
    bhs 2f
    str r2, [r0], #4
    b 1b
2:

    /* Build L1/L2 page tables and enable MMU + caches + high vectors. */
    bl mmu_init_and_enable

    /* Run C++ global constructors (.init_array). */
    ldr r4, =__init_array_start
    ldr r5, =__init_array_end
3:
    cmp r4, r5
    bhs 4f
    ldr r0, [r4], #4
    blx r0
    b 3b
4:

    /* Enter ThreadX RTOS (does not return). */
    bl _tx_initialize_kernel_enter

5:
    b 5b

/* ThreadX calls _tx_initialize_low_level during _tx_initialize_kernel_enter. */
    .global _tx_initialize_low_level
    .type _tx_initialize_low_level, %function
_tx_initialize_low_level:
    ldr r0, =__svc_stack_top
    ldr r1, =_tx_thread_system_stack_ptr
    str r0, [r1]

    ldr r0, =__tx_pool_start
    ldr r1, =_tx_initialize_unused_memory
    str r0, [r1]

    bx lr

/* IRQ entry routed through ThreadX context save/restore. */
    .global _exc_irq
    .type _exc_irq, %function
_exc_irq:
    b _tx_thread_context_save

    .global __tx_irq_processing_return
    .type __tx_irq_processing_return, %function
__tx_irq_processing_return:
    bl aint_irq_dispatch
    b _tx_thread_context_restore

/* Fault handlers: capture registers + fault reason and call C panic handler. */
.macro FAULT_ENTRY name, kind
    .global \name
    .type \name, %function
\name:
    sub lr, lr, #4
    stmdb sp!, {r0-r12, lr}
    mov r0, #\kind
    mov r1, sp
    mrs r2, spsr
    mrc p15, 0, r3, c5, c0, 0   /* DFSR */
    b arch_panic_entry
.endm

FAULT_ENTRY _exc_und,  1
FAULT_ENTRY _exc_swi,  2
FAULT_ENTRY _exc_pabt, 3
FAULT_ENTRY _exc_dabt, 4
FAULT_ENTRY _exc_rsvd, 5
FAULT_ENTRY _exc_fiq,  6

    .global arch_panic_entry
    .type arch_panic_entry, %function
arch_panic_entry:
    /* r0=kind, r1=regs_ptr, r2=spsr, r3=dfsr; fetch dfar/ifsr/ifar into stack args */
    mrc p15, 0, r4, c6, c0, 0   /* DFAR */
    mrc p15, 0, r5, c5, c0, 1   /* IFSR */
    mrc p15, 0, r6, c6, c0, 2   /* IFAR */
    stmdb sp!, {r4-r6}
    bl arch_panic_handler
6:
    b 6b
