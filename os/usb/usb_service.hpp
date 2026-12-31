#ifndef OS_USB_SERVICE_HPP
#define OS_USB_SERVICE_HPP

#include <cstddef>
#include <cstdint>

namespace usb_svc {

struct Stats {
    bool     vbus;
    bool     mounted;
    bool     dtr;
    bool     high_speed;
    uint32_t tx_bytes;
    uint32_t rx_bytes;
    uint32_t tx_drops;
    uint32_t dtr_rises;
    uint32_t resets;
};

using RxCallback = void (*)(uint8_t byte);
using DtrAttachCallback = void (*)();

void init(RxCallback on_rx, DtrAttachCallback on_dtr_rise);
void start_task();

/* Strictly non-blocking TX: drops excess bytes if host isn't reading. */
size_t write(const char *data, size_t len);
bool   connected();
Stats  stats();
void   reconnect();

} // namespace usb_svc

#endif /* OS_USB_SERVICE_HPP */
