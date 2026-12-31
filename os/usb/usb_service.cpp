#include "usb_service.hpp"
#include "tusb.h"
#include "tx_api.h"
#include "udc_nbu2ss.h"

namespace usb_svc {

namespace {

constexpr ULONG kUsbTaskStackBytes = 8192;
constexpr UINT  kUsbTaskPrio       = 4;

TX_THREAD        g_usb_thread;
alignas(8) UCHAR g_usb_stack[kUsbTaskStackBytes];

RxCallback        g_on_rx = nullptr;
DtrAttachCallback g_on_dtr_rise = nullptr;

volatile bool     g_mounted = false;
volatile bool     g_dtr = false;
volatile uint32_t g_tx_bytes = 0;
volatile uint32_t g_rx_bytes = 0;
volatile uint32_t g_tx_drops = 0;
volatile uint32_t g_dtr_rises = 0;
volatile uint32_t g_resets = 0;
volatile bool     g_pending_replay = false;

void usb_task_entry(ULONG) {
    tusb_rhport_init_t dev_init = {
        .role  = TUSB_ROLE_DEVICE,
        .speed = TUSB_SPEED_AUTO
    };
    tusb_init(0, &dev_init);

    for (;;) {
        tud_task();
        if (g_pending_replay) {
            g_pending_replay = false;
            if (g_on_dtr_rise) {
                g_on_dtr_rise();
            }
        }
    }
}

} // namespace

void init(RxCallback on_rx, DtrAttachCallback on_dtr_rise) {
    g_on_rx = on_rx;
    g_on_dtr_rise = on_dtr_rise;
}

void start_task() {
    tx_thread_create(&g_usb_thread,
                     const_cast<CHAR *>("usb"),
                     usb_task_entry,
                     0,
                     g_usb_stack,
                     sizeof(g_usb_stack),
                     kUsbTaskPrio,
                     kUsbTaskPrio,
                     TX_NO_TIME_SLICE,
                     TX_AUTO_START);
}

size_t write(const char *data, size_t len) {
    if (!g_mounted || !g_dtr || !tud_cdc_connected() || len == 0) {
        return 0;
    }
    size_t avail = tud_cdc_write_available();
    if (avail == 0) {
        g_tx_drops += static_cast<uint32_t>(len);
        return 0;
    }
    size_t to_write = (len < avail) ? len : avail;
    size_t written = tud_cdc_write(data, to_write);
    if (written < len) {
        g_tx_drops += static_cast<uint32_t>(len - written);
    }
    g_tx_bytes += static_cast<uint32_t>(written);
    tud_cdc_write_flush();
    return written;
}

bool connected() {
    return g_mounted && g_dtr;
}

Stats stats() {
    Stats s{};
    s.vbus       = udc_hw_vbus_present();
    s.mounted    = g_mounted;
    s.dtr        = g_dtr;
    s.high_speed = udc_hw_is_high_speed();
    s.tx_bytes   = g_tx_bytes;
    s.rx_bytes   = g_rx_bytes;
    s.tx_drops   = g_tx_drops;
    s.dtr_rises  = g_dtr_rises;
    s.resets     = g_resets;
    return s;
}

void reconnect() {
    g_mounted = false;
    g_dtr = false;
    udc_hw_connect(false);
    tx_thread_sleep(50);
    udc_hw_connect(true);
}

} // namespace usb_svc

extern "C" {

void tud_mount_cb(void) {
    usb_svc::g_mounted = true;
    usb_svc::g_resets = usb_svc::g_resets + 1U;
}

void tud_umount_cb(void) {
    usb_svc::g_mounted = false;
    usb_svc::g_dtr = false;
}

void tud_suspend_cb(bool remote_wakeup_en) {
    (void)remote_wakeup_en;
}

void tud_resume_cb(void) {
}

void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts) {
    (void)itf;
    (void)rts;
    bool was_dtr = usb_svc::g_dtr;
    usb_svc::g_dtr = dtr;
    if (!was_dtr && dtr) {
        usb_svc::g_dtr_rises = usb_svc::g_dtr_rises + 1U;
        usb_svc::g_pending_replay = true;
    }
}

void tud_cdc_rx_cb(uint8_t itf) {
    (void)itf;
    uint8_t buf[64];
    while (tud_cdc_available()) {
        uint32_t n = tud_cdc_read(buf, sizeof(buf));
        usb_svc::g_rx_bytes += n;
        if (usb_svc::g_on_rx) {
            for (uint32_t i = 0; i < n; ++i) {
                usb_svc::g_on_rx(buf[i]);
            }
        }
    }
}

} // extern "C"
