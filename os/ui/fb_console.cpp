#include "fb_console.hpp"
#include "fb_renderer.hpp"
#include "board.h"
#include "lcdc_imc.h"
#include "timer.h"
#include "usb_service.hpp"
#include <cstdio>

namespace fb_console {

namespace {

/* Place RGB565 framebuffer in uncached DMA SDRAM section (0x33800000).
 * Large enough for DM-5 (240x320) and LS-100 (176x220). */
__attribute__((section(".dma_uncached"), aligned(64)))
uint16_t g_fb[240 * 320];

fb_ui::FbRenderer g_renderer;
bool              g_ready = false;

} // namespace

void init() {
    const board_ops_t *bd = board_get();
    g_renderer.init(g_fb, bd->lcd_width, bd->lcd_height);
    lcdc_imc_init(bd->lcd_timing, g_fb);
    g_ready = true;
    update_status_bar();
}

void append_text(const char *data, size_t len) {
    if (!g_ready || !data || len == 0) return;
    g_renderer.append_text(data, len, fb_ui::kColorFg);
}

void update_status_bar() {
    if (!g_ready) return;
    const board_ops_t *bd = board_get();
    auto usb = usb_svc::stats();
    uint32_t secs = static_cast<uint32_t>(timer_millis() / 1000ULL);
    char l0[40];
    char l1[40];
    snprintf(l0, sizeof(l0), "%s", bd->name);
    snprintf(l1, sizeof(l1), "UP:%lus USB:%s%s",
             static_cast<unsigned long>(secs),
             usb.mounted ? "UP" : (usb.vbus ? "VB" : "--"),
             usb.dtr ? "/DTR" : "");
    g_renderer.draw_status_bar(l0, l1);
}

} // namespace fb_console
