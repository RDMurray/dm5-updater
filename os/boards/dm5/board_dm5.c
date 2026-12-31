#include "board.h"
#include "mmio.h"
#include "smu_chg_gio.h"
#include "spi.h"
#include "udc_nbu2ss.h"
#include "mmu_cache.h"

/* DM-5 SBPRC channel: default SPI0 (0xC0120000) matches dm5-hardware-spec.md &
 * live QEMU card-detect handler. Override with -DDM5_SBPRC_SPI_CH=1 if needed. */
#ifndef DM5_SBPRC_SPI_CH
#define DM5_SBPRC_SPI_CH 0U
#endif

static const uint8_t k_rows[4] = { 86U, 108U, 109U, 85U };
static const uint8_t k_cols[3] = { 7U, 3U, 2U };

static const char *const k_names[12] = {
    "UNUSED0", "VOICE", "F3",
    "UP",      "DOWN",  "RIGHT",
    "LEFT",    "STOP",  "OK",
    "F1",      "F2",    "REC",
};

/* Verified from DM-5 FUN_301827b6 */
static const lcdc_timing_t k_dm5_lcd_timing = {
    .h_total  = 258U,
    .h_active = 240U,
    .h_sync   = 6U,
    .h_porch  = 12U,
    .v_total  = 338U,
    .v_active = 320U,
    .v_sync   = 6U,
    .v_porch  = 12U,
};

static void dm5_init(void) {
    /* Configure keypad rows as GPIO outputs idling HIGH */
    for (uint32_t r = 0; r < 4U; ++r) {
        chg_set_pinsel(k_rows[r], 0U);
        gio_write(k_rows[r], true);
        gio_set_output(k_rows[r], true);
    }
    /* Configure keypad cols as GPIO inputs with pull-up + input enable (0x5) */
    for (uint32_t c = 0; c < 3U; ++c) {
        chg_set_pinsel(k_cols[c], 0U);
        chg_set_pull(k_cols[c], 0x5U);
        gio_set_output(k_cols[c], false);
    }
    /* Headphone jack detect on GIO 4 (active-high) and ext mic on GIO 6 (active-low).
     * Verified in DM-5 v1.51 FUN_3002ee9c (REPORT-DM5-HP). HOLD is on SBPRC, not GIO 4. */
    chg_set_pinsel(4U, 0U);
    chg_set_pull(4U, 0x4U);
    gio_set_output(4U, false);
    chg_set_pinsel(6U, 0U);
    chg_set_pull(6U, 0x5U);
    gio_set_output(6U, false);

    /* REC (GIO 14) and PLAY (GIO 15) LEDs */
    chg_set_pinsel(14U, 0U);
    chg_set_pinsel(15U, 0U);
    gio_set_output(14U, true);
    gio_set_output(15U, true);
    gio_write(14U, false);
    gio_write(15U, false);

    /* Default backlight on */
    mmio_write32(EM1D_PWM_BL_BASE, 0x80U);
}

static uint32_t dm5_keypad_scan(void) {
    uint32_t mask = 0U;
    for (uint32_t r = 0; r < 4U; ++r) {
        gio_write(k_rows[r], false);
        for (volatile int d = 0; d < 16; ++d) { }
        for (uint32_t c = 0; c < 3U; ++c) {
            if (!gio_read(k_cols[c])) {
                mask |= (1U << (r * 3U + c));
            }
        }
        gio_write(k_rows[r], true);
    }
    return mask;
}

static const char *dm5_key_name(uint8_t bit) {
    return (bit < 12U) ? k_names[bit] : "?";
}

static bool dm5_headphone_inserted(void) {
    return gio_read(4U);
}

static bool dm5_extmic_inserted(void) {
    return !gio_read(6U);
}

static void dm5_led_set(uint8_t led_id, bool on) {
    if (led_id == BOARD_LED_REC) {
        gio_write(14U, on);
    } else if (led_id == BOARD_LED_PLAY) {
        gio_write(15U, on);
    }
}

static void dm5_backlight_set(uint8_t level) {
    mmio_write32(EM1D_PWM_BL_BASE, (uint32_t)level);
}

static int dm5_sbprc_read(uint8_t reg, uint8_t *out) {
    return spi_sbprc_read(DM5_SBPRC_SPI_CH, reg, out);
}

static int dm5_sbprc_write(uint8_t reg, uint8_t val) {
    return spi_sbprc_write(DM5_SBPRC_SPI_CH, reg, val);
}

static int dm5_battery_adc(uint16_t *out_raw) {
    if (!out_raw) return -1;
    uint8_t v = 0;
    int rc = dm5_sbprc_read(0x55U, &v);
    *out_raw = v;
    return rc;
}

static bool dm5_sd_card_present(void) {
    uint8_t v = 1U;
    if (dm5_sbprc_read(0x04U, &v) != 0) return false;
    return (v & 1U) == 0U; /* active-low */
}

static bool dm5_vbus_present(void) {
    return udc_hw_vbus_present();
}

static void dm5_power_off(void) {
    (void)dm5_sbprc_write(0x01U, 0x00U);
    dm5_backlight_set(0U);
    dm5_led_set(BOARD_LED_REC, false);
    dm5_led_set(BOARD_LED_PLAY, false);
    for (;;) {
        arch_wfi();
    }
}

static void dm5_reboot(void) {
    /* Jump to reset vector at 0x30000000 */
    void (*reset_fn)(void) = (void (*)(void))0x30000000U;
    reset_fn();
}

static const board_ops_t k_dm5_board = {
    .name            = "Olympus DM-5",
    .slug            = "dm5",
    .usb_product     = "Olympus DM-5 ThreadX",
    .lcd_width       = 240U,
    .lcd_height      = 320U,
    .key_rows        = 4U,
    .key_cols        = 3U,
    .lcd_timing      = &k_dm5_lcd_timing,
    .init            = dm5_init,
    .keypad_scan     = dm5_keypad_scan,
    .key_name        = dm5_key_name,
    .hold_active        = NULL,
    .headphone_inserted = dm5_headphone_inserted,
    .extmic_inserted    = dm5_extmic_inserted,
    .led_set            = dm5_led_set,
    .backlight_set   = dm5_backlight_set,
    .sbprc_read      = dm5_sbprc_read,
    .sbprc_write     = dm5_sbprc_write,
    .battery_adc     = dm5_battery_adc,
    .sd_card_present = dm5_sd_card_present,
    .vbus_present    = dm5_vbus_present,
    .power_off       = dm5_power_off,
    .reboot          = dm5_reboot,
};

const board_ops_t *board_get(void) {
    return &k_dm5_board;
}
