#include "shell.hpp"
#include "shell_core.hpp"
#include "console.hpp"
#include "board.h"
#include "timer.h"
#include "mmu_cache.h"
#include "udc_nbu2ss.h"
#include "usb_service.hpp"
#include "tx_api.h"
#include <cstdlib>
#include <cstring>

extern TX_BYTE_POOL g_sys_byte_pool;
extern "C" {
extern TX_THREAD *_tx_thread_created_ptr;
extern ULONG      _tx_thread_created_count;
}

namespace shell {

namespace {

constexpr ULONG kShellStackBytes = 12288;
constexpr UINT  kShellPrio       = 12;

TX_THREAD           g_shell_thread;
alignas(8) UCHAR    g_shell_stack[kShellStackBytes];
shell_core::History g_history;

/* VFPv2 concurrency test state */
struct VfpWorkerArgs {
    double        seed;
    uint32_t      iters;
    volatile bool done;
    volatile bool ok;
    double        got;
    double        expected;
};

alignas(8) UCHAR g_vfp_stack_a[4096];
alignas(8) UCHAR g_vfp_stack_b[4096];
TX_THREAD        g_vfp_thread_a;
TX_THREAD        g_vfp_thread_b;

static double vfp_compute(double seed, uint32_t iters) {
    double x = seed;
    double y = seed * 1.000123 + 0.37;
    for (uint32_t i = 0; i < iters; ++i) {
        x = x * 1.000013 + y * 0.000007;
        y = y * 0.999989 + x * 0.000005;
        if ((i & 0xFFU) == 0xFFU) {
            tx_thread_relinquish();
        }
    }
    return x + y;
}

static void vfp_worker_entry(ULONG arg) {
    auto *w = reinterpret_cast<VfpWorkerArgs *>(arg);
    w->got = vfp_compute(w->seed, w->iters);
    double diff = w->got - w->expected;
    if (diff < 0.0) diff = -diff;
    w->ok = (diff == 0.0);
    w->done = true;
}

void cmd_help() {
    console::write_str(
        "Commands:\r\n"
        "  help                           Show this help\r\n"
        "  info                           Board, CPU/MMU/VFP, uptime & USB summary\r\n"
        "  ps                             List ThreadX threads and stack usage\r\n"
        "  mem                            Show ThreadX byte pool stats\r\n"
        "  log [dump|clear|replay|level <err|wrn|inf|dbg>]\r\n"
        "  console [status|mode <mirror|uart|usb>|lcd <on|off>]\r\n"
        "  usb [status|regs|reconnect]    USB CDC-ACM status & diagnostics\r\n"
        "  keys                           Show keypad matrix & HOLD state\r\n"
        "  sbprc [dump|read <r>|write <r> <v>]\r\n"
        "  led <rec|play> <0|1>           Toggle REC/PLAY LEDs\r\n"
        "  backlight <0..255>             Set LCD backlight level\r\n"
        "  md <addr> [words]              Read aligned 32-bit words\r\n"
        "  mw <addr> <val>                Write aligned 32-bit word\r\n"
        "  vfp_test [iters]               Multi-thread VFPv2 context-switch test\r\n"
        "  reboot / poweroff              Reset or power down board\r\n"
    );
}

void cmd_info() {
    const board_ops_t *bd = board_get();
    uint32_t sctlr = arch_read_sctlr();
    uint32_t fpexc = arch_read_fpexc();
    uint64_t ms = timer_millis();
    auto usb = usb_svc::stats();
    uint16_t batt = 0;
    int brc = bd->battery_adc(&batt);
    const char *hold_str = bd->hold_active ? (bd->hold_active() ? "ON" : "OFF") : "N/A";
    const char *hp_str   = bd->headphone_inserted ? (bd->headphone_inserted() ? "IN" : "OUT") : "N/A";
    const char *mic_str  = bd->extmic_inserted ? (bd->extmic_inserted() ? "IN" : "OUT") : "N/A";
    console::printf(
        "Board:   %s (%s)\r\n"
        "LCD:     %ux%u RGB565\r\n"
        "Keypad:  %ux%u, HOLD=%s HP=%s MIC=%s\r\n"
        "Battery: %u (rc=%d), SD=%s\r\n"
        "CPU:     ARM1176JZF-S (MMU=%u D$=%u I$=%u V=%u VFP=%u)\r\n"
        "Uptime:  %llu.%03llu s\r\n"
        "Console: mode=%s lcd=%s ring=%uB drop=%uB\r\n"
        "USB:     vbus=%u mounted=%u dtr=%u speed=%s\r\n",
        bd->name, bd->slug,
        bd->lcd_width, bd->lcd_height,
        bd->key_rows, bd->key_cols, hold_str, hp_str, mic_str,
        static_cast<unsigned>(batt), brc, bd->sd_card_present() ? "IN" : "OUT",
        (sctlr & 1U) ? 1U : 0U,
        (sctlr & 4U) ? 1U : 0U,
        (sctlr & 4096U) ? 1U : 0U,
        (sctlr & 8192U) ? 1U : 0U,
        (fpexc & 0x40000000U) ? 1U : 0U,
        static_cast<unsigned long long>(ms / 1000ULL),
        static_cast<unsigned long long>(ms % 1000ULL),
        console::mode_name(console::get_mode()),
        console::get_lcd_mirror() ? "on" : "off",
        static_cast<unsigned>(console::ring_used()),
        static_cast<unsigned>(console::ring_dropped()),
        usb.vbus ? 1U : 0U,
        usb.mounted ? 1U : 0U,
        usb.dtr ? 1U : 0U,
        usb.high_speed ? "HS" : "FS"
    );
}

void cmd_ps() {
    console::write_str("NAME             PRIO  STATE  RUNS     STACK(free/size)\r\n");
    TX_THREAD *t = _tx_thread_created_ptr;
    ULONG n = _tx_thread_created_count;
    for (ULONG i = 0; i < n && t; ++i) {
        const char *name = t->tx_thread_name ? t->tx_thread_name : "?";
        ULONG sp = reinterpret_cast<ULONG>(t->tx_thread_stack_ptr);
        ULONG start = reinterpret_cast<ULONG>(t->tx_thread_stack_start);
        ULONG free_now = (sp >= start) ? (sp - start) : 0UL;
        console::printf("%-16s %4lu  %5u  %7lu  %lu/%lu\r\n",
                        name,
                        static_cast<unsigned long>(t->tx_thread_priority),
                        static_cast<unsigned>(t->tx_thread_state),
                        static_cast<unsigned long>(t->tx_thread_run_count),
                        static_cast<unsigned long>(free_now),
                        static_cast<unsigned long>(t->tx_thread_stack_size));
        t = t->tx_thread_created_next;
    }
}

void cmd_mem() {
    CHAR *name = nullptr;
    ULONG avail = 0, frags = 0;
    TX_THREAD *first = nullptr;
    ULONG susp = 0;
    TX_BYTE_POOL *next = nullptr;
    tx_byte_pool_info_get(&g_sys_byte_pool, &name, &avail, &frags, &first, &susp, &next);
    console::printf("Pool '%s': free=%lu B, fragments=%lu\r\n",
                    name ? name : "sys",
                    static_cast<unsigned long>(avail),
                    static_cast<unsigned long>(frags));
}

void cmd_log(int argc, char *argv[]) {
    if (argc < 2 || std::strcmp(argv[1], "dump") == 0) {
        console::dump_ring_to_console();
        return;
    }
    if (std::strcmp(argv[1], "clear") == 0) {
        console::clear_ring();
        console::write_str("Log ring cleared.\r\n");
    } else if (std::strcmp(argv[1], "replay") == 0) {
        console::replay_to_usb();
    } else if (std::strcmp(argv[1], "level") == 0 && argc >= 3) {
        if (std::strcmp(argv[2], "err") == 0) console::set_level(console::Level::Err);
        else if (std::strcmp(argv[2], "wrn") == 0) console::set_level(console::Level::Wrn);
        else if (std::strcmp(argv[2], "inf") == 0) console::set_level(console::Level::Inf);
        else if (std::strcmp(argv[2], "dbg") == 0) console::set_level(console::Level::Dbg);
        else { console::write_str("Usage: log level <err|wrn|inf|dbg>\r\n"); return; }
        console::printf("Log level: %s\r\n", console::level_name(console::get_level()));
    } else {
        console::write_str("Usage: log [dump|clear|replay|level <err|wrn|inf|dbg>]\r\n");
    }
}

void cmd_console(int argc, char *argv[]) {
    if (argc < 2 || std::strcmp(argv[1], "status") == 0) {
        console::printf("mode=%s lcd=%s ring=%uB drop=%uB\r\n",
                        console::mode_name(console::get_mode()),
                        console::get_lcd_mirror() ? "on" : "off",
                        static_cast<unsigned>(console::ring_used()),
                        static_cast<unsigned>(console::ring_dropped()));
        return;
    }
    if (std::strcmp(argv[1], "mode") == 0 && argc >= 3) {
        if (std::strcmp(argv[2], "mirror") == 0) console::set_mode(console::Mode::Mirror);
        else if (std::strcmp(argv[2], "uart") == 0) console::set_mode(console::Mode::Uart);
        else if (std::strcmp(argv[2], "usb") == 0) console::set_mode(console::Mode::Usb);
        else { console::write_str("Usage: console mode <mirror|uart|usb>\r\n"); return; }
        console::printf("Console mode: %s\r\n", console::mode_name(console::get_mode()));
    } else if (std::strcmp(argv[1], "lcd") == 0 && argc >= 3) {
        bool on = (std::strcmp(argv[2], "on") == 0 || std::strcmp(argv[2], "1") == 0);
        console::set_lcd_mirror(on);
        console::printf("LCD mirror: %s\r\n", on ? "on" : "off");
    } else {
        console::write_str("Usage: console [status|mode <mirror|uart|usb>|lcd <on|off>]\r\n");
    }
}

void cmd_usb(int argc, char *argv[]) {
    if (argc >= 2 && std::strcmp(argv[1], "reconnect") == 0) {
        console::write_str("Reconnecting USB D+ pull-up...\r\n");
        usb_svc::reconnect();
        return;
    }
    if (argc >= 2 && std::strcmp(argv[1], "regs") == 0) {
        console::printf("CTRL=%08x STAT=%08x ADDR=%08x ISTA=%08x IENA=%08x\r\n",
                        static_cast<unsigned>(udc_read(UDC_USB_CONTROL)),
                        static_cast<unsigned>(udc_read(UDC_USB_STATUS)),
                        static_cast<unsigned>(udc_read(UDC_USB_ADDRESS)),
                        static_cast<unsigned>(udc_read(UDC_USB_INT_STA)),
                        static_cast<unsigned>(udc_read(UDC_USB_INT_ENA)));
        return;
    }
    auto s = usb_svc::stats();
    console::printf("vbus=%u mounted=%u dtr=%u speed=%s tx=%lu rx=%lu drops=%lu dtr_rises=%lu resets=%lu\r\n",
                    s.vbus ? 1U : 0U, s.mounted ? 1U : 0U, s.dtr ? 1U : 0U,
                    s.high_speed ? "HS" : "FS",
                    static_cast<unsigned long>(s.tx_bytes),
                    static_cast<unsigned long>(s.rx_bytes),
                    static_cast<unsigned long>(s.tx_drops),
                    static_cast<unsigned long>(s.dtr_rises),
                    static_cast<unsigned long>(s.resets));
}

void cmd_keys() {
    const board_ops_t *bd = board_get();
    uint32_t mask = bd->keypad_scan();
    const char *hold_str = bd->hold_active ? (bd->hold_active() ? "ON" : "OFF") : "N/A";
    const char *hp_str   = bd->headphone_inserted ? (bd->headphone_inserted() ? "IN" : "OUT") : "N/A";
    const char *mic_str  = bd->extmic_inserted ? (bd->extmic_inserted() ? "IN" : "OUT") : "N/A";
    console::printf("mask=0x%08x hold=%s hp=%s mic=%s pressed:",
                    static_cast<unsigned>(mask), hold_str, hp_str, mic_str);
    bool any = false;
    for (uint8_t i = 0; i < static_cast<uint8_t>(bd->key_rows * bd->key_cols); ++i) {
        if (mask & (1U << i)) {
            console::printf(" %s", bd->key_name(i));
            any = true;
        }
    }
    if (!any) console::write_str(" (none)");
    console::write_str("\r\n");
}

void cmd_sbprc(int argc, char *argv[]) {
    const board_ops_t *bd = board_get();
    if (argc >= 3 && std::strcmp(argv[1], "read") == 0) {
        uint8_t reg = static_cast<uint8_t>(std::strtoul(argv[2], nullptr, 0));
        uint8_t val = 0;
        int rc = bd->sbprc_read(reg, &val);
        console::printf("sbprc[0x%02x] = 0x%02x (rc=%d)\r\n", reg, val, rc);
        return;
    }
    if (argc >= 4 && std::strcmp(argv[1], "write") == 0) {
        uint8_t reg = static_cast<uint8_t>(std::strtoul(argv[2], nullptr, 0));
        uint8_t val = static_cast<uint8_t>(std::strtoul(argv[3], nullptr, 0));
        int rc = bd->sbprc_write(reg, val);
        console::printf("sbprc[0x%02x] <- 0x%02x (rc=%d)\r\n", reg, val, rc);
        return;
    }
    uint8_t regs[] = { 0x01, 0x03, 0x04, 0x46, 0x47, 0x49, 0x4C, 0x52, 0x55, 0x62 };
    for (uint8_t r : regs) {
        uint8_t v = 0;
        int rc = bd->sbprc_read(r, &v);
        console::printf("  [0x%02x] = 0x%02x (rc=%d)\r\n", r, v, rc);
    }
}

void cmd_vfp_test(int argc, char *argv[]) {
    uint32_t iters = (argc >= 2) ? static_cast<uint32_t>(std::strtoul(argv[1], nullptr, 0)) : 5000U;
    if (iters < 100U) iters = 100U;
    if (iters > 200000U) iters = 200000U;

    VfpWorkerArgs a{ 1.234567, iters, false, false, 0.0, 0.0 };
    VfpWorkerArgs b{ 7.654321, iters, false, false, 0.0, 0.0 };
    a.expected = vfp_compute(a.seed, iters);
    b.expected = vfp_compute(b.seed, iters);

    tx_thread_create(&g_vfp_thread_a, const_cast<CHAR *>("vfp_a"), vfp_worker_entry,
                     reinterpret_cast<ULONG>(&a), g_vfp_stack_a, sizeof(g_vfp_stack_a),
                     kShellPrio, kShellPrio, 1, TX_AUTO_START);
    tx_thread_create(&g_vfp_thread_b, const_cast<CHAR *>("vfp_b"), vfp_worker_entry,
                     reinterpret_cast<ULONG>(&b), g_vfp_stack_b, sizeof(g_vfp_stack_b),
                     kShellPrio, kShellPrio, 1, TX_AUTO_START);

    while (!a.done || !b.done) {
        tx_thread_sleep(1);
    }
    tx_thread_terminate(&g_vfp_thread_a);
    tx_thread_delete(&g_vfp_thread_a);
    tx_thread_terminate(&g_vfp_thread_b);
    tx_thread_delete(&g_vfp_thread_b);

    bool ok = a.ok && b.ok;
    console::printf("vfp_test (%lu iters): %s (A=%s B=%s)\r\n",
                    static_cast<unsigned long>(iters),
                    ok ? "PASS" : "FAIL",
                    a.ok ? "ok" : "MISMATCH",
                    b.ok ? "ok" : "MISMATCH");
}

void exec_line(char *line) {
    char *argv[shell_core::kMaxArgs];
    int argc = shell_core::tokenize(line, argv);
    if (argc == 0) return;
    const char *cmd = argv[0];

    if (std::strcmp(cmd, "help") == 0) cmd_help();
    else if (std::strcmp(cmd, "info") == 0) cmd_info();
    else if (std::strcmp(cmd, "ps") == 0) cmd_ps();
    else if (std::strcmp(cmd, "mem") == 0) cmd_mem();
    else if (std::strcmp(cmd, "log") == 0) cmd_log(argc, argv);
    else if (std::strcmp(cmd, "console") == 0) cmd_console(argc, argv);
    else if (std::strcmp(cmd, "usb") == 0) cmd_usb(argc, argv);
    else if (std::strcmp(cmd, "keys") == 0) cmd_keys();
    else if (std::strcmp(cmd, "sbprc") == 0) cmd_sbprc(argc, argv);
    else if (std::strcmp(cmd, "led") == 0 && argc >= 3) {
        uint8_t id = (std::strcmp(argv[1], "play") == 0) ? BOARD_LED_PLAY : BOARD_LED_REC;
        bool on = std::strtoul(argv[2], nullptr, 0) != 0;
        board_get()->led_set(id, on);
        console::printf("led %s = %u\r\n", argv[1], on ? 1U : 0U);
    } else if (std::strcmp(cmd, "backlight") == 0 && argc >= 2) {
        uint8_t lvl = static_cast<uint8_t>(std::strtoul(argv[1], nullptr, 0) & 0xFFU);
        board_get()->backlight_set(lvl);
        console::printf("backlight = %u\r\n", lvl);
    } else if (std::strcmp(cmd, "md") == 0 && argc >= 2) {
        uintptr_t addr = static_cast<uintptr_t>(std::strtoul(argv[1], nullptr, 0)) & ~3U;
        uint32_t words = (argc >= 3) ? static_cast<uint32_t>(std::strtoul(argv[2], nullptr, 0)) : 4U;
        if (words > 64U) words = 64U;
        for (uint32_t i = 0; i < words; ++i) {
            if ((i & 3U) == 0U) console::printf("%08x:", static_cast<unsigned>(addr + i * 4U));
            console::printf(" %08x", static_cast<unsigned>(*reinterpret_cast<volatile uint32_t *>(addr + i * 4U)));
            if ((i & 3U) == 3U || i + 1U == words) console::write_str("\r\n");
        }
    } else if (std::strcmp(cmd, "mw") == 0 && argc >= 3) {
        uintptr_t addr = static_cast<uintptr_t>(std::strtoul(argv[1], nullptr, 0)) & ~3U;
        uint32_t val = static_cast<uint32_t>(std::strtoul(argv[2], nullptr, 0));
        *reinterpret_cast<volatile uint32_t *>(addr) = val;
        console::printf("%08x <- %08x\r\n", static_cast<unsigned>(addr), static_cast<unsigned>(val));
    } else if (std::strcmp(cmd, "vfp_test") == 0) {
        cmd_vfp_test(argc, argv);
    } else if (std::strcmp(cmd, "reboot") == 0) {
        console::write_str("Rebooting...\r\n");
        board_get()->reboot();
    } else if (std::strcmp(cmd, "poweroff") == 0) {
        console::write_str("Powering off...\r\n");
        board_get()->power_off();
    } else {
        console::printf("Unknown command '%s'. Type 'help'.\r\n", cmd);
    }
}

void shell_task_entry(ULONG) {
    char line[shell_core::kLineMax];
    size_t pos = 0;
    console::write_str("> ");

    for (;;) {
        int ch = console::pop_rx_byte(0xFFFFFFFFU);
        if (ch < 0) continue;

        if (ch == '\r' || ch == '\n') {
            console::write_str("\r\n");
            line[pos] = '\0';
            if (pos > 0) {
                g_history.push(line);
                exec_line(line);
            }
            pos = 0;
            console::write_str("> ");
        } else if (ch == 0x08 || ch == 0x7F) {
            if (pos > 0) {
                --pos;
                console::write_str("\b \b");
            }
        } else if (ch == 0x03) { /* Ctrl+C */
            pos = 0;
            console::write_str("^C\r\n> ");
        } else if (ch >= 0x20 && ch <= 0x7E) {
            if (pos + 1U < sizeof(line)) {
                line[pos++] = static_cast<char>(ch);
                char c = static_cast<char>(ch);
                console::write_raw(&c, 1);
            }
        }
    }
}

} // namespace

void start_task() {
    tx_thread_create(&g_shell_thread,
                     const_cast<CHAR *>("shell"),
                     shell_task_entry,
                     0,
                     g_shell_stack,
                     sizeof(g_shell_stack),
                     kShellPrio,
                     kShellPrio,
                     TX_NO_TIME_SLICE,
                     TX_AUTO_START);
}

} // namespace shell
