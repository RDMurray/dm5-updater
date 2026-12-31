#ifndef EM1D_UART_H
#define EM1D_UART_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*uart_rx_cb_t)(uint8_t byte, void *ctx);

void uart_init(void);
void uart_set_rx_callback(uart_rx_cb_t cb, void *ctx);

/* Polled TX safe during early boot and fault panic handlers */
void uart_putc_polled(char c);
void uart_puts_polled(const char *s);
void uart_write_polled(const char *data, size_t len);

/* Non-blocking RX ring pop (returns -1 if empty) */
int  uart_getc_nonblock(void);

#ifdef __cplusplus
}
#endif

#endif /* EM1D_UART_H */
