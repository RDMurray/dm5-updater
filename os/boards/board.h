#ifndef EM1D_BOARD_H
#define EM1D_BOARD_H

#include <stdbool.h>
#include <stdint.h>
#include "lcdc_imc.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BOARD_LED_REC  = 0,
    BOARD_LED_PLAY = 1,
} board_led_t;

typedef struct {
    const char *name;
    const char *slug;
    const char *usb_product;
    uint16_t lcd_width;
    uint16_t lcd_height;
    uint8_t  key_rows;
    uint8_t  key_cols;
    const lcdc_timing_t *lcd_timing;

    void        (*init)(void);
    uint32_t    (*keypad_scan)(void);
    const char *(*key_name)(uint8_t bit);
    bool        (*hold_active)(void);
    bool        (*headphone_inserted)(void);
    bool        (*extmic_inserted)(void);
    void        (*led_set)(uint8_t led_id, bool on);
    void        (*backlight_set)(uint8_t level);
    int         (*sbprc_read)(uint8_t reg, uint8_t *out);
    int         (*sbprc_write)(uint8_t reg, uint8_t val);
    int         (*battery_adc)(uint16_t *out_raw);
    bool        (*sd_card_present)(void);
    bool        (*vbus_present)(void);
    void        (*power_off)(void);
    void        (*reboot)(void);
} board_ops_t;

const board_ops_t *board_get(void);

#ifdef __cplusplus
}
#endif

#endif /* EM1D_BOARD_H */
