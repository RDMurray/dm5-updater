#include "tx_api.h"
#include "aint.h"
#include "timer.h"
#include "uart.h"
#include "board.h"
#include "core/console.hpp"
#include "core/rtos.hpp"
#include "shell/shell.hpp"
#include "ui/fb_console.hpp"
#include "usb/usb_service.hpp"

extern "C" {
extern uint8_t __tx_pool_start[];
extern uint8_t __tx_pool_end[];
extern TX_BYTE_POOL g_sys_byte_pool;
void os_set_sys_pool_ready(void);
}

namespace {

rtos::StaticThread<4096> g_board_thread;
rtos::StaticThread<4096> g_ui_thread;

void on_uart_rx(uint8_t byte, void *) {
    console::push_rx_byte(byte);
}

void on_usb_rx(uint8_t byte) {
    console::push_rx_byte(byte);
}

void on_usb_dtr_rise() {
    console::replay_to_usb();
}

void board_task_entry(ULONG) {
    const board_ops_t *bd = board_get();
    bool heartbeat = false;
    uint32_t tick = 0;
    for (;;) {
        if ((tick++ % 10U) == 0U) {
            heartbeat = !heartbeat;
            bd->led_set(BOARD_LED_PLAY, heartbeat);
        }
        rtos::sleep_ms(50);
    }
}

void ui_task_entry(ULONG) {
    for (;;) {
        fb_console::update_status_bar();
        rtos::sleep_ms(500);
    }
}

} // namespace

extern "C" void tx_application_define(void *first_unused_memory) {
    (void)first_unused_memory;

    /* Initialize 28 MiB ThreadX system byte pool (0x31C00000 - 0x337FFFFF). */
    ULONG pool_bytes = static_cast<ULONG>(__tx_pool_end - __tx_pool_start);
    tx_byte_pool_create(&g_sys_byte_pool,
                        const_cast<CHAR *>("sys_pool"),
                        __tx_pool_start,
                        pool_bytes);
    os_set_sys_pool_ready();

    aint_init();
    board_get()->init();
    timer_init();
    uart_init();
    uart_set_rx_callback(on_uart_rx, nullptr);

    console::init();
    fb_console::init();

    LOG_INF("boot", "=== ThreadX OS for %s ===", board_get()->name);
    LOG_INF("boot", "SoC=EM1-D512 CPU=ARM1176JZF-S VFPv2=ON Pool=%lu MiB",
            static_cast<unsigned long>(pool_bytes / (1024UL * 1024UL)));
    LOG_INF("boot", "Dual console ready (UART0 + USB-CDC 1209:0001 + LCD)");

    usb_svc::init(on_usb_rx, on_usb_dtr_rise);
    usb_svc::start_task();
    shell::start_task();
    g_board_thread.start("board", board_task_entry, 0, 16);
    g_ui_thread.start("ui", ui_task_entry, 0, 20);
}
