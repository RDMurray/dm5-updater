#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/console_ring.hpp"
#include "shell/shell_core.hpp"
#include "ui/fb_renderer.hpp"

static void test_log_ring_wrap_and_replay() {
    LogRing<16> ring;
    assert(ring.size() == 0);
    assert(ring.dropped() == 0);

    ring.append_cstr("Hello, ");
    ring.append_cstr("World!");
    assert(ring.size() == 13);

    char out[32]{};
    size_t n = ring.copy_out(out, sizeof(out) - 1);
    assert(n == 13);
    assert(std::strcmp(out, "Hello, World!") == 0);

    // Trigger wrap-around
    ring.append_cstr("0123456789");
    assert(ring.size() == 16);
    assert(ring.dropped() == 7);

    std::string replayed;
    ring.replay([&](const char *chunk, size_t len) {
        replayed.append(chunk, len);
    });
    assert(replayed == "World!0123456789");

    ring.clear();
    assert(ring.size() == 0);
    assert(ring.dropped() == 0);
}

static void test_shell_tokenize_and_history() {
    char line[] = "  sbprc   write\t0x49  0xAC  \r\n";
    char *argv[shell_core::kMaxArgs]{};
    int argc = shell_core::tokenize(line, argv);
    assert(argc == 4);
    assert(std::strcmp(argv[0], "sbprc") == 0);
    assert(std::strcmp(argv[1], "write") == 0);
    assert(std::strcmp(argv[2], "0x49") == 0);
    assert(std::strcmp(argv[3], "0xAC") == 0);

    shell_core::History hist;
    hist.push("info");
    hist.push("info"); // deduplicate consecutive
    assert(hist.count() == 1);
    hist.push("ps");
    assert(std::strcmp(hist.get(0), "ps") == 0);
    assert(std::strcmp(hist.get(1), "info") == 0);
    for (int i = 0; i < 12; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "cmd%d", i);
        hist.push(buf);
    }
    assert(hist.count() == shell_core::kHistoryCap);
    assert(std::strcmp(hist.get(0), "cmd11") == 0);
}

static void test_fb_renderer() {
    // Test both DM-5 (240x320) and LS-100 (176x220) geometries
    for (auto [w, h] : {std::pair<uint16_t, uint16_t>{240, 320}, {176, 220}}) {
        std::vector<uint16_t> fb(static_cast<size_t>(w) * h, 0);
        fb_ui::FbRenderer r;
        r.init(fb.data(), w, h);
        assert(r.cols() == w / 8);
        assert(r.rows() == h / 8);
        r.draw_status_bar("Olympus Test", "UP:1s USB:UP/DTR");
        // Verify top bar is painted with bar color or text color
        bool has_bar = false;
        for (uint16_t x = 0; x < w; ++x) {
            if (fb[x] == fb_ui::kColorBarBg) has_bar = true;
        }
        assert(has_bar);

        // Append enough lines to trigger scroll
        for (int i = 0; i < 60; ++i) {
            const char *msg = "Hello ThreadX!\r\n";
            r.append_text(msg, std::strlen(msg));
        }
        bool has_fg = false;
        for (size_t i = static_cast<size_t>(16) * w; i < fb.size(); ++i) {
            if (fb[i] == fb_ui::kColorFg) { has_fg = true; break; }
        }
        assert(has_fg);
        assert(r.cursor_row() == r.rows() - 1);
    }
}

int main() {
    test_log_ring_wrap_and_replay();
    test_shell_tokenize_and_history();
    test_fb_renderer();
    std::puts("ALL HOST UNIT TESTS PASSED");
    return 0;
}
