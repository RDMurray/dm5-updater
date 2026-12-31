#include "board.h"
#include "mmio.h"
#include "smu_chg_gio.h"
#include "spi.h"
#include "udc_nbu2ss.h"
#include "mmu_cache.h"

#define LS100_SBPRC_SPI_CH 0U

static const uint8_t k_rows[5] = { 86U, 108U, 109U, 85U, 111U };
static const uint8_t k_cols[4] = { 7U, 3U, 2U, 8U };

static const char *const k_names[20] = {
    "R0C0", "R0C1", "R0C2", "R0C3",
    "R1C0", "R1C1", "R1C2", "R1C3",
    "R2C0", "R2C1", "R2C2", "R2C3",
    "F1",   "R3C1", "R3C2", "R3C3",
    "R4C0", "R4C1", "R4C2", "R4C3",
};

/* Verified from LS-100 FUN_30099a7a / FUN_3009986c */
static const lcdc_timing_t k_ls100_lcd_timing = {
    .h_total  = 194U,
    .h_active = 176U,
    .h_sync   = 6U,
    .h_porch  = 12U,
    .v_total  = 238U,
    .v_active = 220U,
    .v_sync   = 6U,
    .v_porch  = 12U,
};

static int ls100_sbprc_read(uint8_t reg, uint8_t *out) {
    return spi_sbprc_read(LS100_SBPRC_SPI_CH, reg, out);
}

static int ls100_sbprc_write(uint8_t reg, uint8_t val) {
    return spi_sbprc_write(LS100_SBPRC_SPI_CH, reg, val);
}

static void ls100_backlight_set(uint8_t level) {
    /* Traced SBPRC backlight setup: 0x46=3, 0x47=1, 0x4C=0x5F, 0x49=duty */
    (void)ls100_sbprc_write(0x46U, 0x03U);
    (void)ls100_sbprc_write(0x47U, 0x01U);
    (void)ls100_sbprc_write(0x4CU, 0x5FU);
    (void)ls100_sbprc_write(0x49U, level);
}

static void ls100_init(void) {
    for (uint32_t r = 0; r < 5U; ++r) {
        chg_set_pinsel(k_rows[r], 0U);
        gio_write(k_rows[r], true);
        gio_set_output(k_rows[r], true);
    }
    for (uint32_t c = 0; c < 4U; ++c) {
        chg_set_pinsel(k_cols[c], 0U);
        chg_set_pull(k_cols[c], 0x5U);
        gio_set_output(k_cols[c], false);
    }
    chg_set_pinsel(4U, 0U);
    chg_set_pull(4U, 0x5U);
    gio_set_output(4U, false);

    /* REC/PLAY LED indicators if mapped on board */
    chg_set_pinsel(14U, 0U);
    chg_set_pinsel(15U, 0U);
    gio_set_output(14U, true);
    gio_set_output(15U, true);
    gio_write(14U, false);
    gio_write(15U, false);

    /* Enable backlight (traced healthy ramp target 0xAC) */
    ls100_backlight_set(0xACU);
}

static uint32_t ls100_keypad_scan(void) {
    uint32_t mask = 0U;
    for (uint32_t r = 0; r < 5U; ++r) {
        gio_write(k_rows[r], false);
        for (volatile int d = 0; d < 16; ++d) { }
        for (uint32_t c = 0; c < 4U; ++c) {
            if (!gio_read(k_cols[c])) {
                mask |= (1U << (r * 4U + c));
            }
        }
        gio_write(k_rows[r], true);
    }
    return mask;
}

static const char *ls100_key_name(uint8_t bit) {
    return (bit < 20U) ? k_names[bit] : "?";
}

static bool ls100_hold_active(void) {
    return !gio_read(4U);
}

static void ls100_led_set(uint8_t led_id, bool on) {
    if (led_id == BOARD_LED_REC) {
        gio_write(14U, on);
    } else if (led_id == BOARD_LED_PLAY) {
        gio_write(15U, on);
    }
}

static int ls100_battery_adc(uint16_t *out_raw) {
    if (!out_raw) return -1;
    uint8_t ctrl = 0;
    uint8_t val = 0;
    (void)ls100_sbprc_read(0x52U, &ctrl);
    (void)ls100_sbprc_write(0x52U, (uint8_t)(ctrl | 1U));
    (void)ls100_sbprc_write(0x55U, 0xFFU); /* convert strobe */
    int rc = ls100_sbprc_read(0x55U, &val);
    *out_raw = val;
    return rc;
}

static bool ls100_sd_card_present(void) {
    uint8_t v = 1U;
    if (ls100_sbprc_read(0x04U, &v) != 0) return false;
    return (v & 1U) == 0U; /* active-low */
}

static bool ls100_vbus_present(void) {
    return udc_hw_vbus_present();
}

static void ls100_power_off(void) {
    /* Wait for SBPRC reg 0x01 bit 0 handshake (matches stock power-off) */
    uint8_t st = 0;
    for (int i = 0; i < 100; ++i) {
        if (ls100_sbprc_read(0x01U, &st) == 0 && (st & 1U)) break;
    }
    ls100_backlight_set(0U);
    ls100_led_set(BOARD_LED_REC, false);
    ls100_led_set(BOARD_LED_PLAY, false);
    for (;;) {
        arch_wfi();
    }
}

static void ls100_reboot(void) {
    void (*reset_fn)(void) = (void (*)(void))0x30000000U;
    reset_fn();
}

static const board_ops_t k_ls100_board = {
    .name            = "Olympus LS-100",
    .slug            = "ls100",
    .usb_product     = "Olympus LS-100 ThreadX",
    .lcd_width       = 176U,
    .lcd_height      = 220U,
    .key_rows        = 5U,
    .key_cols        = 4U,
    .lcd_timing      = &k_ls100_lcd_timing,
    .init            = ls100_init,
    .keypad_scan     = ls100_keypad_scan,
    .key_name        = ls100_key_name,
    .hold_active        = ls100_hold_active,
    .headphone_inserted = NULL,
    .extmic_inserted    = NULL,
    .led_set            = ls100_led_set,
    .backlight_set   = ls100_backlight_set,
    .sbprc_read      = ls100_sbprc_read,
    .sbprc_write     = ls100_sbprc_write,
    .battery_adc     = ls100_battery_adc,
    .sd_card_present = ls100_sd_card_present,
    .vbus_present    = ls100_vbus_present,
    .power_off       = ls100_power_off,
    .reboot          = ls100_reboot,
};

const board_ops_t *board_get(void) {
    return &k_ls100_board;
}
