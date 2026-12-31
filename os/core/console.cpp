#include "console.hpp"
#include "console_ring.hpp"
#include "fb_console.hpp"
#include "uart.h"
#include "timer.h"
#include "usb_service.hpp"
#include "tx_api.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace console {

namespace {

constexpr size_t kRxQueueSize = 512;

LogRing<65536>   g_ring;
TX_MUTEX         g_log_mtx;
bool             g_mtx_ready = false;

volatile uint8_t g_rx_buf[kRxQueueSize];
volatile size_t  g_rx_head = 0;
volatile size_t  g_rx_tail = 0;
TX_SEMAPHORE     g_rx_sem;
bool             g_sem_ready = false;

volatile Mode    g_mode = Mode::Mirror;
volatile Level   g_level = Level::Inf;
volatile bool    g_lcd_mirror = true;

void route_bytes(const char *data, size_t len, bool is_log_line) {
    Mode m = g_mode;
    if (m == Mode::Mirror || m == Mode::Uart) {
        uart_write_polled(data, len);
    }
    if ((m == Mode::Mirror || m == Mode::Usb) && usb_svc::connected()) {
        usb_svc::write(data, len);
    }
    if (is_log_line && g_lcd_mirror) {
        fb_console::append_text(data, len);
    }
}

void lock_if_ready() {
    if (g_mtx_ready && tx_thread_identify() != nullptr) {
        tx_mutex_get(&g_log_mtx, TX_WAIT_FOREVER);
    }
}

void unlock_if_ready() {
    if (g_mtx_ready && tx_thread_identify() != nullptr) {
        tx_mutex_put(&g_log_mtx);
    }
}

} // namespace

void init() {
    if (!g_mtx_ready) {
        g_mtx_ready = (tx_mutex_create(&g_log_mtx, const_cast<CHAR *>("log_mtx"), TX_INHERIT) == TX_SUCCESS);
    }
    if (!g_sem_ready) {
        g_sem_ready = (tx_semaphore_create(&g_rx_sem, const_cast<CHAR *>("rx_sem"), 0) == TX_SUCCESS);
    }
    g_ring.clear();
}

void set_mode(Mode m) { g_mode = m; }
Mode get_mode() { return g_mode; }

const char *mode_name(Mode m) {
    switch (m) {
    case Mode::Mirror: return "mirror";
    case Mode::Uart:   return "uart";
    case Mode::Usb:    return "usb";
    }
    return "unknown";
}

void set_level(Level lvl) { g_level = lvl; }
Level get_level() { return g_level; }

const char *level_name(Level lvl) {
    switch (lvl) {
    case Level::Err: return "ERR";
    case Level::Wrn: return "WRN";
    case Level::Inf: return "INF";
    case Level::Dbg: return "DBG";
    }
    return "INF";
}

void set_lcd_mirror(bool enabled) { g_lcd_mirror = enabled; }
bool get_lcd_mirror() { return g_lcd_mirror; }

void write_raw(const char *data, size_t len) {
    if (!data || len == 0) return;
    lock_if_ready();
    route_bytes(data, len, false);
    unlock_if_ready();
}

void write_str(const char *s) {
    if (s) write_raw(s, std::strlen(s));
}

void printf(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    size_t len = (static_cast<size_t>(n) < sizeof(buf)) ? static_cast<size_t>(n) : (sizeof(buf) - 1U);
    write_raw(buf, len);
}

void log(Level lvl, const char *tag, const char *fmt, ...) {
    if (static_cast<uint8_t>(lvl) > static_cast<uint8_t>(g_level)) {
        return;
    }
    char line[384];
    uint64_t ms = timer_millis();
    int hdr = snprintf(line, sizeof(line), "[%06llu.%03llu] %s %s: ",
                       static_cast<unsigned long long>(ms / 1000ULL),
                       static_cast<unsigned long long>(ms % 1000ULL),
                       level_name(lvl),
                       tag ? tag : "os");
    if (hdr < 0) hdr = 0;
    size_t off = (static_cast<size_t>(hdr) < sizeof(line)) ? static_cast<size_t>(hdr) : (sizeof(line) - 1U);

    va_list ap;
    va_start(ap, fmt);
    int body = vsnprintf(line + off, sizeof(line) - off, fmt, ap);
    va_end(ap);
    if (body > 0) {
        size_t blen = static_cast<size_t>(body);
        if (off + blen < sizeof(line)) off += blen;
        else off = sizeof(line) - 1U;
    }
    if (off + 2U < sizeof(line)) {
        line[off++] = '\r';
        line[off++] = '\n';
        line[off] = '\0';
    }

    lock_if_ready();
    g_ring.append(line, off);
    route_bytes(line, off, true);
    unlock_if_ready();
}

void replay_to_usb() {
    if (!usb_svc::connected()) return;
    lock_if_ready();
    static const char kBanner[] = "\r\n--- Boot/Log Ring Replay ---\r\n";
    usb_svc::write(kBanner, sizeof(kBanner) - 1U);
    g_ring.replay([](const char *chunk, size_t len) {
        /* Chunk writes so CDC TX FIFO stays responsive */
        size_t off = 0;
        while (off < len) {
            size_t step = len - off;
            if (step > 256U) step = 256U;
            size_t w = usb_svc::write(chunk + off, step);
            if (w == 0) break; /* non-blocking: stop if host stalls */
            off += w;
        }
    });
    static const char kEnd[] = "--- End Replay ---\r\n> ";
    usb_svc::write(kEnd, sizeof(kEnd) - 1U);
    unlock_if_ready();
}

void dump_ring_to_console() {
    lock_if_ready();
    g_ring.replay([](const char *chunk, size_t len) {
        route_bytes(chunk, len, false);
    });
    unlock_if_ready();
}

void clear_ring() {
    lock_if_ready();
    g_ring.clear();
    unlock_if_ready();
}

size_t ring_used() { return g_ring.size(); }
size_t ring_dropped() { return g_ring.dropped(); }

void push_rx_byte(uint8_t byte) {
    size_t next = (g_rx_head + 1U) % kRxQueueSize;
    if (next != g_rx_tail) {
        g_rx_buf[g_rx_head] = byte;
        g_rx_head = next;
        if (g_sem_ready) {
            tx_semaphore_put(&g_rx_sem);
        }
    }
}

int pop_rx_byte(uint32_t timeout_ms) {
    if (g_rx_head == g_rx_tail) {
        if (!g_sem_ready) return -1;
        ULONG wait = (timeout_ms == 0xFFFFFFFFU) ? TX_WAIT_FOREVER : timeout_ms;
        if (tx_semaphore_get(&g_rx_sem, wait) != TX_SUCCESS) {
            return -1;
        }
    }
    if (g_rx_head == g_rx_tail) return -1;
    uint8_t b = g_rx_buf[g_rx_tail];
    g_rx_tail = (g_rx_tail + 1U) % kRxQueueSize;
    return static_cast<int>(b);
}

} // namespace console
