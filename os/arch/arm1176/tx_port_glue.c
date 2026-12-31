#include <stdint.h>
#include "tx_api.h"
#include "mmu_cache.h"

/* Polled UART helper implemented in os/soc/em1d/uart.c */
extern void uart_puts_polled(const char *s);
extern int  snprintf(char *buf, size_t cap, const char *fmt, ...);

/* System byte pool handle initialized in os/main.cpp */
TX_BYTE_POOL g_sys_byte_pool;
static volatile uint8_t g_sys_pool_ready = 0;

void os_set_sys_pool_ready(void) {
    g_sys_pool_ready = 1;
}

void arch_panic_handler(uint32_t kind, const uint32_t *regs, uint32_t spsr, uint32_t dfsr,
                        uint32_t dfar, uint32_t ifsr, uint32_t ifar) {
    static const char *const names[] = {
        "UNKNOWN", "UND", "SWI", "PABT", "DABT", "RSVD", "FIQ"
    };
    const char *kname = (kind < 7U) ? names[kind] : "FAULT";
    char buf[256];
    uart_puts_polled("\r\n*** THREADX OS PANIC: ");
    uart_puts_polled(kname);
    uart_puts_polled(" ***\r\n");
    snprintf(buf, sizeof(buf),
             "SPSR=%08x DFSR=%08x DFAR=%08x IFSR=%08x IFAR=%08x\r\n"
             "R0=%08x R1=%08x R2=%08x R3=%08x\r\n"
             "R4=%08x R5=%08x R6=%08x R7=%08x\r\n"
             "R8=%08x R9=%08x R10=%08x R11=%08x\r\n"
             "R12=%08x PC=%08x\r\n",
             (unsigned)spsr, (unsigned)dfsr, (unsigned)dfar, (unsigned)ifsr, (unsigned)ifar,
             (unsigned)regs[0], (unsigned)regs[1], (unsigned)regs[2], (unsigned)regs[3],
             (unsigned)regs[4], (unsigned)regs[5], (unsigned)regs[6], (unsigned)regs[7],
             (unsigned)regs[8], (unsigned)regs[9], (unsigned)regs[10], (unsigned)regs[11],
             (unsigned)regs[12], (unsigned)regs[13]);
    uart_puts_polled(buf);
    for (;;) {
        arch_wfi();
    }
}

void _tx_thread_stack_error_handler(TX_THREAD *thread_ptr) {
    uart_puts_polled("\r\n*** THREADX STACK OVERFLOW: ");
    if (thread_ptr && thread_ptr->tx_thread_name) {
        uart_puts_polled(thread_ptr->tx_thread_name);
    }
    uart_puts_polled(" ***\r\n");
    for (;;) {
        arch_wfi();
    }
}

void *os_malloc(size_t size) {
    if (!g_sys_pool_ready || size == 0U) return NULL;
    VOID *ptr = NULL;
    if (tx_byte_allocate(&g_sys_byte_pool, &ptr, (ULONG)size, TX_NO_WAIT) == TX_SUCCESS) {
        return ptr;
    }
    return NULL;
}

void os_free(void *ptr) {
    if (ptr && g_sys_pool_ready) {
        tx_byte_release(ptr);
    }
}
