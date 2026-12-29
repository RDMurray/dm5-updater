#include "folder_mode.h"

/* Stock PrefDateTime.c (Stage 0x73) runtime state block in firmware .bss (_DAT_301a36fc).
 * Verified from FUN_301a3350, FUN_301a303a, FUN_301a30ca, FUN_301a35c0:
 *   st[0]  = active field (1=Year, 2=Month, 3=Day, 4=Hour, 5=Minute)
 *   st[2..3] = blink state (uint32_t)
 *   st[4]  = year   (2000..2079)
 *   st[5]  = month  (1..12)
 *   st[6]  = day-of-week
 *   st[7]  = day    (1..31)
 *   st[8]  = hour   (0..23)
 *   st[9]  = minute (0..59)
 *   st[12] = sub-state (1=editing, 2=saved, 3=initial-setup next)
 */
#define DM5_PREF_DT_STATE_ADDR ((volatile int16_t *)0x31674814)

#define CLOCK_FIELD_YEAR       1
#define CLOCK_FIELD_MONTH      2
#define CLOCK_FIELD_DAY        3
#define CLOCK_FIELD_HOUR       4
#define CLOCK_FIELD_MINUTE     5

/* Debounce delay (ms) used ONLY during held-key auto-repeat (UP_REP / DOWN_REP).
 * Single UP/DOWN/LEFT/RIGHT/F2 presses speak immediately with 0 ms delay.
 */
#define CLOCK_REPEAT_SPEAK_MS  150

static char g_clock_speak_buf[64];
static char g_clock_last_spoken[64];

static const char * const k_month_names[12] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};

static void clock_speak_str(const char *s) {
    if (!s || !s[0]) return;
    size_t n = dm5_strlen(s);
    if (n >= sizeof(g_clock_last_spoken)) n = sizeof(g_clock_last_spoken) - 1;
    dm5_memcpy(g_clock_last_spoken, s, n);
    g_clock_last_spoken[n] = '\0';
    fmode_tts_speak_ascii(g_clock_last_spoken);
}

static void clock_format_hour_value(int hour, int is_24h, int is_en, char *out, size_t out_sz) {
    if (hour < 0) hour = 0;
    if (hour > 23) hour = 23;
    if (is_24h || !is_en) {
        update_snprintf(out, out_sz, "%d", hour);
    } else {
        int h12 = hour % 12;
        if (h12 == 0) h12 = 12;
        update_snprintf(out, out_sz, "%d %s", h12, (hour < 12) ? "AM" : "PM");
    }
}

/* Speaks ONLY the currently selected component (not the whole date and time).
 * - include_label == 0 (UP/DOWN value change): speaks just the value (e.g. "2026", "December", "29", "3 PM", "45").
 * - include_label == 1 (LEFT/RIGHT field move): speaks field + value (e.g. "Hour 3 PM", "Minute 45", "Year 2026").
 */
static void clock_speak_component(const volatile int16_t *st, int include_label) {
    int field = (int)st[0];
    int is_en = (fw_get_tts_lang() == 1u) ? 1 : 0;
    int is_24h = (fw_get_time_format() != 0) ? 1 : 0;

    g_clock_speak_buf[0] = '\0';
    switch (field) {
    case CLOCK_FIELD_YEAR: {
        int year = (int)st[4];
        if (include_label && is_en) {
            update_snprintf(g_clock_speak_buf, sizeof(g_clock_speak_buf), "Year %d", year);
        } else {
            update_snprintf(g_clock_speak_buf, sizeof(g_clock_speak_buf), "%d", year);
        }
        break;
    }
    case CLOCK_FIELD_MONTH: {
        int mon = (int)st[5];
        if (is_en && mon >= 1 && mon <= 12) {
            if (include_label) {
                update_snprintf(g_clock_speak_buf, sizeof(g_clock_speak_buf), "Month %s", k_month_names[mon - 1]);
            } else {
                update_snprintf(g_clock_speak_buf, sizeof(g_clock_speak_buf), "%s", k_month_names[mon - 1]);
            }
        } else {
            update_snprintf(g_clock_speak_buf, sizeof(g_clock_speak_buf), "%d", mon);
        }
        break;
    }
    case CLOCK_FIELD_DAY: {
        int day = (int)st[7];
        if (include_label && is_en) {
            update_snprintf(g_clock_speak_buf, sizeof(g_clock_speak_buf), "Day %d", day);
        } else {
            update_snprintf(g_clock_speak_buf, sizeof(g_clock_speak_buf), "%d", day);
        }
        break;
    }
    case CLOCK_FIELD_HOUR: {
        char hbuf[24];
        clock_format_hour_value((int)st[8], is_24h, is_en, hbuf, sizeof(hbuf));
        if (include_label && is_en) {
            update_snprintf(g_clock_speak_buf, sizeof(g_clock_speak_buf), "Hour %s", hbuf);
        } else {
            update_snprintf(g_clock_speak_buf, sizeof(g_clock_speak_buf), "%s", hbuf);
        }
        break;
    }
    case CLOCK_FIELD_MINUTE: {
        int min = (int)st[9];
        if (include_label && is_en) {
            update_snprintf(g_clock_speak_buf, sizeof(g_clock_speak_buf), "Minute %d", min);
        } else {
            update_snprintf(g_clock_speak_buf, sizeof(g_clock_speak_buf), "%d", min);
        }
        break;
    }
    default:
        return;
    }

    clock_speak_str(g_clock_speak_buf);
}

static void clock_handle_f2_format_toggle(volatile int16_t *st) {
    int field = (int)st[0];
    int is_en = (fw_get_tts_lang() == 1u) ? 1 : 0;

    fw_geal_stop_timer(2);

    if (field == CLOCK_FIELD_YEAR || field == CLOCK_FIELD_MONTH || field == CLOCK_FIELD_DAY) {
        int df = fw_get_date_format();
        int nf = (df == 0) ? 1 : (df == 1) ? 2 : 0;
        fw_set_date_format(nf);
        fw_pref_dt_layout_date();
        fw_pref_dt_reset_blink();
        fw_pref_dt_move_arrows();
        fw_pref_dt_draw_digits();
        fw_pref_dt_update_f2();
        fw_trgt_redraw(3);

        if (is_en) {
            const char *lbl = (nf == 0) ? "Year Month Day" :
                              (nf == 1) ? "Month Day Year" : "Day Month Year";
            clock_speak_str(lbl);
        } else {
            clock_speak_component(st, 0);
        }
    } else {
        int tf = fw_get_time_format();
        int ntf = (tf == 0) ? 1 : 0;
        fw_set_time_format(ntf);
        fw_pref_dt_layout_ampm();
        fw_status_bar_refresh_time();
        fw_pref_dt_reset_blink();
        fw_pref_dt_move_arrows();
        fw_pref_dt_draw_digits();
        fw_pref_dt_update_f2();
        fw_trgt_redraw(3);

        if (is_en) {
            char hbuf[24];
            clock_format_hour_value((int)st[8], ntf, 1, hbuf, sizeof(hbuf));
            update_snprintf(g_clock_speak_buf, sizeof(g_clock_speak_buf),
                            "%s, %s", ntf ? "24 hour" : "12 hour", hbuf);
            clock_speak_str(g_clock_speak_buf);
        } else {
            clock_speak_component(st, 0);
        }
    }
}

void fmode_clock_format_state(char *out, size_t out_sz) {
    const volatile int16_t *st = DM5_PREF_DT_STATE_ADDR;
    update_snprintf(
        out, out_sz,
        "clockstate: field=%d y=%d m=%d d=%d H=%d M=%d df=%d tf=%d spoken=\"%s\"",
        (int)st[0], (int)st[4], (int)st[5], (int)st[7], (int)st[8], (int)st[9],
        fw_get_date_format(), fw_get_time_format(), g_clock_last_spoken);
}

/* Replaces PrefDateTime.c on_event (0x30c96948 -> stock 0x301a38c1).
 * When Voice Guidance is ON and the screen is active (submode == 1):
 *   - Eliminates the stock 2,000 ms delay timer (FUN_30207e92(2, 2000)) on UP/DOWN/LEFT/RIGHT.
 *   - Speaks ONLY the component being edited instead of reading the entire date & time.
 *   - Suppresses key-click beeps on UP/DOWN/LEFT/RIGHT/F2 (matching stock FUN_3021d2ea on other
 *     screens) so SYSCNT bit 0x20 does not tear down our warm Wolfson DAC / AUDDEV stream.
 *   - Preserves 100% stock behavior when Voice Guidance is OFF, during animations, and for
 *     OK/F1/F3/MENU/VOICE/blink/system events.
 */
__attribute__((used))
void hook_pref_datetime_on_event(int16_t *ev) {
    if (!ev || fw_geal_stage_get_submode() != 1 || !fw_is_voice_guide_on()) {
        fw_pref_datetime_on_event(ev);
        return;
    }

    volatile int16_t *st = DM5_PREF_DT_STATE_ADDR;

    /* Timer 2: fires after held-key auto-repeat settles -> speak ONLY the active component */
    if (ev[0] == 2 && ev[1] == 2) {
        fw_geal_stop_timer(2);
        clock_speak_component(st, 0);
        return;
    }

    if (ev[0] == DM5_EV_KEY) {
        uint16_t key = (uint16_t)ev[1];

        if (key == DM5_KEY_UP || key == DM5_KEY_DOWN) {
            fw_geal_stop_timer(2);
            fw_geal_reset_repeat();
            if (key == DM5_KEY_UP) {
                fw_pref_dt_inc();
            } else {
                fw_pref_dt_dec();
            }
            fw_pref_dt_reset_blink();
            fw_pref_dt_draw_digits();
            fw_trgt_redraw(3);
            clock_speak_component(st, 0);
            return;
        }

        if (key == DM5_KEY_LEFT || key == DM5_KEY_RIGHT) {
            fw_geal_stop_timer(2);
            int cur = (int)st[0];
            st[0] = (int16_t)((key == DM5_KEY_LEFT)
                                  ? fw_pref_dt_prev_field(cur)
                                  : fw_pref_dt_next_field(cur));
            fw_pref_dt_reset_blink();
            fw_pref_dt_move_arrows();
            fw_pref_dt_draw_digits();
            fw_pref_dt_update_f2();
            fw_trgt_redraw(3);
            clock_speak_component(st, 1);
            return;
        }

        if (key == DM5_KEY_UP_REP || key == DM5_KEY_DOWN_REP) {
            if (*(int32_t *)(ev + 2) != 1) {
                return;
            }
            if (fw_geal_repeat_get() != 0) {
                if (fw_geal_repeat_inc() >= 0x1a) {
                    fw_geal_reset_repeat();
                }
                return;
            }
            if (key == DM5_KEY_UP_REP) {
                fw_pref_dt_inc();
            } else {
                fw_pref_dt_dec();
            }
            fw_pref_dt_reset_blink();
            fw_pref_dt_draw_digits();
            if (fw_pref_dt_matches_init() == 1) {
                fw_geal_repeat_inc();
            }
            fw_geal_set_timer(2, CLOCK_REPEAT_SPEAK_MS);
            fw_trgt_redraw(3);
            return;
        }

        if (key == DM5_KEY_F2) {
            clock_handle_f2_format_toggle(st);
            return;
        }
    }

    fw_pref_datetime_on_event(ev);
}
