#include "uart.h"
#include "aint.h"
#include "mmio.h"

/* EMMA Mobile 8250_em UART0 (32-bit register stride) */
#define UART_RBR (EM1D_UART0_BASE + 0x00U)
#define UART_THR (EM1D_UART0_BASE + 0x00U)
#define UART_IER (EM1D_UART0_BASE + 0x04U)
#define UART_IIR (EM1D_UART0_BASE + 0x08U)
#define UART_FCR (EM1D_UART0_BASE + 0x0CU)
#define UART_LCR (EM1D_UART0_BASE + 0x10U)
#define UART_MCR (EM1D_UART0_BASE + 0x14U)
#define UART_LSR (EM1D_UART0_BASE + 0x18U)

#define UART_LSR_DR   0x01U
#define UART_LSR_THRE 0x20U

#define UART_RX_BUF_SZ 512U

static volatile uint8_t  g_rx_buf[UART_RX_BUF_SZ];
static volatile uint32_t g_rx_head = 0;
static volatile uint32_t g_rx_tail = 0;
static uart_rx_cb_t      g_rx_cb = (uart_rx_cb_t)0;
static void             *g_rx_ctx = (void *)0;

static void uart0_isr(uint32_t irq, void *ctx) {
    (void)irq;
    (void)ctx;
    while (mmio_read32(UART_LSR) & UART_LSR_DR) {
        uint8_t b = (uint8_t)(mmio_read32(UART_RBR) & 0xFFU);
        uint32_t next = (g_rx_head + 1U) % UART_RX_BUF_SZ;
        if (next != g_rx_tail) {
            g_rx_buf[g_rx_head] = b;
            g_rx_head = next;
        }
        if (g_rx_cb) {
            g_rx_cb(b, g_rx_ctx);
        }
    }
}

void uart_init(void) {
    mmio_write32(UART_IER, 0x00U);
    mmio_write32(UART_LCR, 0x03U); /* 8N1, DLAB=0 */
    mmio_write32(UART_FCR, 0x07U); /* Enable & reset FIFOs */
    mmio_write32(UART_MCR, 0x03U); /* DTR + RTS */
    g_rx_head = 0;
    g_rx_tail = 0;
    aint_register(EM1D_IRQ_UART0, uart0_isr, (void *)0);
    aint_enable(EM1D_IRQ_UART0);
    mmio_write32(UART_IER, 0x01U); /* RX Data Available IRQ */
}

void uart_set_rx_callback(uart_rx_cb_t cb, void *ctx) {
    g_rx_cb = cb;
    g_rx_ctx = ctx;
}

void uart_putc_polled(char c) {
    uint32_t spins = 0;
    while (((mmio_read32(UART_LSR) & UART_LSR_THRE) == 0U) && spins < 100000U) {
        ++spins;
    }
    mmio_write32(UART_THR, (uint32_t)(unsigned char)c);
}

void uart_puts_polled(const char *s) {
    if (!s) return;
    while (*s) {
        uart_putc_polled(*s++);
    }
}

void uart_write_polled(const char *data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        uart_putc_polled(data[i]);
    }
}

int uart_getc_nonblock(void) {
    if (g_rx_head == g_rx_tail) return -1;
    uint8_t b = g_rx_buf[g_rx_tail];
    g_rx_tail = (g_rx_tail + 1U) % UART_RX_BUF_SZ;
    return (int)b;
}
