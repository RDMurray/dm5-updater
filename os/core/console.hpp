#ifndef OS_CORE_CONSOLE_HPP
#define OS_CORE_CONSOLE_HPP

#include <cstddef>
#include <cstdint>

namespace console {

enum class Mode : uint8_t {
    Mirror = 0, /* UART0 + USB-CDC (when DTR=1) + optional LCD */
    Uart   = 1, /* UART0 only */
    Usb    = 2, /* USB-CDC only */
};

enum class Level : uint8_t {
    Err = 0,
    Wrn = 1,
    Inf = 2,
    Dbg = 3,
};

void  init();
void  set_mode(Mode m);
Mode  get_mode();
const char *mode_name(Mode m);

void  set_level(Level lvl);
Level get_level();
const char *level_name(Level lvl);

void  set_lcd_mirror(bool enabled);
bool  get_lcd_mirror();

/* Raw unformatted console write (routes per mode, never blocks on USB). */
void  write_raw(const char *data, size_t len);
void  write_str(const char *s);
void  printf(const char *fmt, ...);

/* Structured timestamped log written into 64 KiB ring + active outputs. */
void  log(Level lvl, const char *tag, const char *fmt, ...);

/* Replay 64 KiB ring buffer to USB-CDC (on DTR rise or `log replay`). */
void  replay_to_usb();
void  dump_ring_to_console();
void  clear_ring();
size_t ring_used();
size_t ring_dropped();

/* Unified shell input queue fed by UART0 ISR and TinyUSB CDC RX callback. */
void  push_rx_byte(uint8_t byte);
int   pop_rx_byte(uint32_t timeout_ms);

} // namespace console

#define LOG_ERR(tag, fmt, ...) console::log(console::Level::Err, tag, fmt, ##__VA_ARGS__)
#define LOG_WRN(tag, fmt, ...) console::log(console::Level::Wrn, tag, fmt, ##__VA_ARGS__)
#define LOG_INF(tag, fmt, ...) console::log(console::Level::Inf, tag, fmt, ##__VA_ARGS__)
#define LOG_DBG(tag, fmt, ...) console::log(console::Level::Dbg, tag, fmt, ##__VA_ARGS__)

#endif /* OS_CORE_CONSOLE_HPP */
