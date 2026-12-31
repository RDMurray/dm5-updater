#ifndef EM1D_TX_PORT_WRAPPER_H
#define EM1D_TX_PORT_WRAPPER_H

/* Include the upstream ThreadX ARM11/GNU port header first. */
#include_next "tx_port.h"

/* Upstream ThreadX ARM11/GNU tx_port.h omits "cc" and "memory" clobbers from
 * TX_DISABLE / TX_RESTORE and writes CPSR_cxsf (overwriting NZCV flags).
 * Clang 21 can hoist `cmp` across TX_RESTORE and branch on clobbered flags
 * (observed in _tx_thread_shell_entry jumping to NULL when exiting a thread).
 * Fix both: restore only control bits (CPSR_c) and declare "cc", "memory".
 */
#ifndef __thumb__
#undef TX_DISABLE
#undef TX_RESTORE

#ifdef TX_ENABLE_FIQ_SUPPORT
#define TX_DISABLE  __asm__ volatile (" mrs %0, cpsr\n orr %1, %0, #0xC0\n msr cpsr_c, %1 " \
                                      : "=r" (interrupt_save), "=r" (tx_temp) :: "cc", "memory");
#else
#define TX_DISABLE  __asm__ volatile (" mrs %0, cpsr\n orr %1, %0, #0x80\n msr cpsr_c, %1 " \
                                      : "=r" (interrupt_save), "=r" (tx_temp) :: "cc", "memory");
#endif

#define TX_RESTORE  __asm__ volatile (" msr cpsr_c, %0 " \
                                      :: "r" (interrupt_save) : "cc", "memory");
#endif

#endif /* EM1D_TX_PORT_WRAPPER_H */
