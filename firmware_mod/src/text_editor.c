#include "folder_mode.h"

#define TEXT_EDIT_REPEAT_SPEAK_MS 150
#define TEXT_EDIT_VIEW_WIDTH      18

static const char k_set_lower[]  = "abcdefghijklmnopqrstuvwxyz";
static const char k_set_upper[]  = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
static const char k_set_digits[] = "0123456789";
static const char k_set_sym[]    = " _-.()!&$@#+',";

static const char *charset_chars(TextEditCharset set, size_t *out_len) {
    switch (set) {
    case TEXT_EDIT_SET_LOWER:  *out_len = sizeof(k_set_lower) - 1u;  return k_set_lower;
    case TEXT_EDIT_SET_UPPER:  *out_len = sizeof(k_set_upper) - 1u;  return k_set_upper;
    case TEXT_EDIT_SET_DIGITS: *out_len = sizeof(k_set_digits) - 1u; return k_set_digits;
    case TEXT_EDIT_SET_SYM:    *out_len = sizeof(k_set_sym) - 1u;    return k_set_sym;
    default:                   *out_len = sizeof(k_set_lower) - 1u;  return k_set_lower;
    }
}

static const char *charset_tag(TextEditCharset set) {
    switch (set) {
    case TEXT_EDIT_SET_LOWER:  return "abc";
    case TEXT_EDIT_SET_UPPER:  return "ABC";
    case TEXT_EDIT_SET_DIGITS: return "123";
    case TEXT_EDIT_SET_SYM:    return "SYM";
    default:                   return "abc";
    }
}

static const char *charset_spoken_name(TextEditCharset set) {
    switch (set) {
    case TEXT_EDIT_SET_LOWER:  return "lowercase";
    case TEXT_EDIT_SET_UPPER:  return "uppercase";
    case TEXT_EDIT_SET_DIGITS: return "numbers";
    case TEXT_EDIT_SET_SYM:    return "symbols";
    default:                   return "lowercase";
    }
}

/* All state lives in overlay .bss (0x33600000+), never on USRAPP's 4 KiB stack. */
static int               g_ed_active = 0;
static TextEditCallbacks g_ed_cbs;
static char              g_ed_title[48];
static uint16_t          g_ed_buf_w[FMODE_MAX_NAME];
static uint16_t          g_ed_suffix_w[16];
static uint16_t          g_ed_full_w[FMODE_MAX_NAME];
static size_t            g_ed_len = 0;
static size_t            g_ed_cur = 0;
static size_t            g_ed_max_chars = FMODE_MAX_NAME - 1;
static TextEditCharset   g_ed_set = TEXT_EDIT_SET_LOWER;
static char              g_ed_err[64];
static char              g_ed_speak_buf[200];
static char              g_ed_last_spoken[128];
static char              g_ed_dbg_text[FMODE_MAX_NAME];
static char              g_ed_dbg_suffix[16];

static void format_char_spoken(uint16_t c, char *out, size_t out_sz) {
    if (c >= 'A' && c <= 'Z') {
        update_snprintf(out, out_sz, "capital %c", (char)c);
    } else if (c >= 'a' && c <= 'z') {
        update_snprintf(out, out_sz, "%c", (char)c);
    } else if (c >= '0' && c <= '9') {
        update_snprintf(out, out_sz, "%c", (char)c);
    } else {
        const char *name = NULL;
        switch (c) {
        case ' ':  name = "space";       break;
        case '_':  name = "underscore";  break;
        case '-':  name = "hyphen";      break;
        case '.':  name = "period";      break;
        case '(':  name = "left paren";  break;
        case ')':  name = "right paren"; break;
        case '!':  name = "exclamation"; break;
        case '&':  name = "ampersand";   break;
        case '$':  name = "dollar";      break;
        case '@':  name = "at sign";     break;
        case '#':  name = "hash";        break;
        case '+':  name = "plus";        break;
        case '\'': name = "apostrophe";  break;
        case ',':  name = "comma";       break;
        default:   name = NULL;          break;
        }
        if (name) {
            update_snprintf(out, out_sz, "%s", name);
        } else if (c > 0x20u && c < 0x7Fu) {
            update_snprintf(out, out_sz, "%c", (char)c);
        } else {
            update_snprintf(out, out_sz, "character %u", (unsigned)c);
        }
    }
}

static void format_char_display(uint16_t c, char *out, size_t out_sz) {
    if (c == ' ') {
        update_snprintf(out, out_sz, "SPACE");
    } else if (c >= 0x21u && c < 0x7Fu) {
        update_snprintf(out, out_sz, "'%c'", (char)c);
    } else {
        update_snprintf(out, out_sz, "U+%04X", (unsigned)c);
    }
}

static void ed_speak_ascii(const char *s) {
    if (!s || !s[0]) return;
    size_t n = dm5_strlen(s);
    if (n >= sizeof(g_ed_last_spoken)) n = sizeof(g_ed_last_spoken) - 1;
    dm5_memcpy(g_ed_last_spoken, s, n);
    g_ed_last_spoken[n] = '\0';
    fmode_tts_speak_ascii(g_ed_last_spoken);
}

static void ed_speak_current_pos(void) {
    if (g_ed_cur < g_ed_len) {
        char ch_buf[24];
        format_char_spoken(g_ed_buf_w[g_ed_cur], ch_buf, sizeof(ch_buf));
        ed_speak_ascii(ch_buf);
    } else if (g_ed_len == 0) {
        ed_speak_ascii("Empty");
    } else {
        ed_speak_ascii("end");
    }
}

static void ed_speak_readback(void) {
    char text_a[FMODE_MAX_NAME];
    dm5_utf16_to_ascii(text_a, sizeof(text_a), g_ed_buf_w);

    char suf_a[24];
    suf_a[0] = '\0';
    if (g_ed_suffix_w[0] != 0) {
        char raw_suf[16];
        dm5_utf16_to_ascii(raw_suf, sizeof(raw_suf), g_ed_suffix_w);
        if (raw_suf[0] == '.') {
            update_snprintf(suf_a, sizeof(suf_a), " dot %s", raw_suf + 1);
        } else {
            update_snprintf(suf_a, sizeof(suf_a), " %s", raw_suf);
        }
    }

    if (g_ed_len == 0) {
        update_snprintf(g_ed_speak_buf, sizeof(g_ed_speak_buf),
                        "Empty%s, %s", suf_a, charset_spoken_name(g_ed_set));
    } else if (g_ed_cur < g_ed_len) {
        char ch_buf[24];
        format_char_spoken(g_ed_buf_w[g_ed_cur], ch_buf, sizeof(ch_buf));
        update_snprintf(g_ed_speak_buf, sizeof(g_ed_speak_buf),
                        "%s%s, cursor at %s, %s",
                        text_a, suf_a, ch_buf, charset_spoken_name(g_ed_set));
    } else {
        update_snprintf(g_ed_speak_buf, sizeof(g_ed_speak_buf),
                        "%s%s, at end, %s",
                        text_a, suf_a, charset_spoken_name(g_ed_set));
    }
    ed_speak_ascii(g_ed_speak_buf);
}

static void ed_request_redraw(void) {
    if (g_ed_cbs.on_redraw) {
        g_ed_cbs.on_redraw();
    }
}

static int ed_step_char(int dir) {
    size_t set_len = 0;
    const char *chars = charset_chars(g_ed_set, &set_len);
    if (set_len == 0) return -1;

    if (g_ed_cur >= g_ed_len) {
        if (g_ed_len >= g_ed_max_chars) {
            return -1; /* Buffer full */
        }
        char ch = (dir > 0) ? chars[0] : chars[set_len - 1u];
        g_ed_buf_w[g_ed_len] = (uint16_t)(uint8_t)ch;
        g_ed_len++;
        g_ed_buf_w[g_ed_len] = 0;
        /* Keep cursor on the newly inserted char so further UP/DOWN cycles it */
        g_ed_cur = g_ed_len - 1u;
        return 0;
    }

    uint16_t cur_ch = g_ed_buf_w[g_ed_cur];
    int found = -1;
    for (size_t i = 0; i < set_len; i++) {
        if ((uint16_t)(uint8_t)chars[i] == cur_ch) {
            found = (int)i;
            break;
        }
    }

    int next_idx;
    if (found < 0) {
        next_idx = (dir > 0) ? 0 : (int)(set_len - 1u);
    } else if (dir > 0) {
        next_idx = (found + 1 >= (int)set_len) ? 0 : (found + 1);
    } else {
        next_idx = (found == 0) ? (int)(set_len - 1u) : (found - 1);
    }

    g_ed_buf_w[g_ed_cur] = (uint16_t)(uint8_t)chars[next_idx];
    return 0;
}

static void ed_build_full_name(void) {
    dm5_utf16_copy(g_ed_full_w, FMODE_MAX_NAME, g_ed_buf_w);
    if (g_ed_suffix_w[0] != 0) {
        dm5_utf16_append(g_ed_full_w, FMODE_MAX_NAME, g_ed_suffix_w);
    }
}

void text_editor_open(const char *title,
                      const uint16_t *initial_w,
                      const uint16_t *suffix_w,
                      size_t max_chars,
                      TextEditCharset initial_set,
                      const TextEditCallbacks *cbs) {
    fw_geal_stop_timer(2);
    dm5_memset(&g_ed_cbs, 0, sizeof(g_ed_cbs));
    if (cbs) {
        g_ed_cbs = *cbs;
    }

    g_ed_title[0] = '\0';
    if (title) {
        size_t tlen = dm5_strlen(title);
        if (tlen >= sizeof(g_ed_title)) tlen = sizeof(g_ed_title) - 1u;
        dm5_memcpy(g_ed_title, title, tlen);
        g_ed_title[tlen] = '\0';
    }

    g_ed_max_chars = (max_chars > 0 && max_chars < FMODE_MAX_NAME)
                         ? max_chars
                         : (FMODE_MAX_NAME - 1u);

    g_ed_buf_w[0] = 0;
    if (initial_w) {
        dm5_utf16_copy(g_ed_buf_w, g_ed_max_chars + 1u, initial_w);
    }
    g_ed_len = dm5_utf16_len(g_ed_buf_w);
    g_ed_cur = g_ed_len; /* Start at append slot for quick typing; LEFT edits existing text */

    g_ed_suffix_w[0] = 0;
    if (suffix_w) {
        dm5_utf16_copy(g_ed_suffix_w, sizeof(g_ed_suffix_w) / sizeof(g_ed_suffix_w[0]), suffix_w);
    }

    g_ed_set = (initial_set >= TEXT_EDIT_SET_LOWER && initial_set <= TEXT_EDIT_SET_SYM)
                   ? initial_set
                   : TEXT_EDIT_SET_LOWER;
    g_ed_err[0] = '\0';
    g_ed_last_spoken[0] = '\0';
    g_ed_active = 1;

    ed_request_redraw();

    /* Opening announcement */
    if (g_ed_len == 0) {
        update_snprintf(g_ed_speak_buf, sizeof(g_ed_speak_buf),
                        "%s, empty, %s",
                        g_ed_title[0] ? g_ed_title : "Edit text",
                        charset_spoken_name(g_ed_set));
    } else {
        char text_a[FMODE_MAX_NAME];
        dm5_utf16_to_ascii(text_a, sizeof(text_a), g_ed_buf_w);
        if (g_ed_suffix_w[0] != 0) {
            char raw_suf[16];
            dm5_utf16_to_ascii(raw_suf, sizeof(raw_suf), g_ed_suffix_w);
            if (raw_suf[0] == '.') {
                update_snprintf(g_ed_speak_buf, sizeof(g_ed_speak_buf),
                                "%s, %s dot %s, at end",
                                g_ed_title[0] ? g_ed_title : "Edit text",
                                text_a, raw_suf + 1);
            } else {
                update_snprintf(g_ed_speak_buf, sizeof(g_ed_speak_buf),
                                "%s, %s %s, at end",
                                g_ed_title[0] ? g_ed_title : "Edit text",
                                text_a, raw_suf);
            }
        } else {
            update_snprintf(g_ed_speak_buf, sizeof(g_ed_speak_buf),
                            "%s, %s, at end",
                            g_ed_title[0] ? g_ed_title : "Edit text",
                            text_a);
        }
    }
    ed_speak_ascii(g_ed_speak_buf);
}

void text_editor_close(void) {
    fw_geal_stop_timer(2);
    g_ed_active = 0;
    g_ed_err[0] = '\0';
}

int text_editor_is_active(void) {
    return g_ed_active;
}

void text_editor_on_timer(void) {
    if (!g_ed_active) return;
    fw_geal_stop_timer(2);
    if (fw_is_voice_guide_on()) {
        ed_speak_current_pos();
    }
}

void text_editor_handle_key(uint16_t key, int16_t *ev) {
    if (!g_ed_active) return;

    switch (key) {
    case DM5_KEY_UP:
    case DM5_KEY_DOWN: {
        fw_geal_stop_timer(2);
        g_ed_err[0] = '\0';
        int rc = ed_step_char((key == DM5_KEY_UP) ? 1 : -1);
        ed_request_redraw();
        if (rc != 0) {
            if (fw_is_voice_guide_on()) {
                ed_speak_ascii("Full");
            } else {
                fw_geal_beep(0x800);
            }
        } else if (fw_is_voice_guide_on()) {
            ed_speak_current_pos();
        } else {
            fw_geal_beep((key == DM5_KEY_UP) ? 1 : 8);
        }
        return;
    }

    case DM5_KEY_UP_REP:
    case DM5_KEY_DOWN_REP: {
        if (*(int32_t *)(ev + 2) != 1) return;
        g_ed_err[0] = '\0';
        if (ed_step_char((key == DM5_KEY_UP_REP) ? 1 : -1) == 0) {
            ed_request_redraw();
            if (fw_is_voice_guide_on()) {
                fw_geal_set_timer(2, TEXT_EDIT_REPEAT_SPEAK_MS);
            }
        }
        return;
    }

    case DM5_KEY_LEFT:
        fw_geal_stop_timer(2);
        g_ed_err[0] = '\0';
        if (g_ed_cur > 0) {
            g_ed_cur--;
            ed_request_redraw();
            if (fw_is_voice_guide_on()) {
                ed_speak_current_pos();
            } else {
                fw_geal_beep(1);
            }
        } else if (fw_is_voice_guide_on()) {
            ed_speak_ascii("start");
        } else {
            fw_geal_beep(0x20);
        }
        return;

    case DM5_KEY_RIGHT:
        fw_geal_stop_timer(2);
        g_ed_err[0] = '\0';
        if (g_ed_cur < g_ed_len) {
            g_ed_cur++;
            ed_request_redraw();
            if (fw_is_voice_guide_on()) {
                ed_speak_current_pos();
            } else {
                fw_geal_beep(8);
            }
        } else if (fw_is_voice_guide_on()) {
            ed_speak_ascii("end");
        } else {
            fw_geal_beep(0x20);
        }
        return;

    case DM5_KEY_F1: {
        /* Delete / Backspace */
        fw_geal_stop_timer(2);
        g_ed_err[0] = '\0';
        if (g_ed_len == 0) {
            if (fw_is_voice_guide_on()) {
                ed_speak_ascii("Empty");
            } else {
                fw_geal_beep(0x20);
            }
            return;
        }
        uint16_t deleted = 0;
        if (g_ed_cur < g_ed_len) {
            deleted = g_ed_buf_w[g_ed_cur];
            for (size_t i = g_ed_cur; i < g_ed_len; i++) {
                g_ed_buf_w[i] = g_ed_buf_w[i + 1u];
            }
            g_ed_len--;
        } else {
            deleted = g_ed_buf_w[g_ed_len - 1u];
            g_ed_len--;
            g_ed_cur = g_ed_len;
            g_ed_buf_w[g_ed_len] = 0;
        }
        ed_request_redraw();
        if (fw_is_voice_guide_on()) {
            char del_a[24];
            format_char_spoken(deleted, del_a, sizeof(del_a));
            if (g_ed_len == 0) {
                update_snprintf(g_ed_speak_buf, sizeof(g_ed_speak_buf), "Deleted %s, empty", del_a);
            } else if (g_ed_cur < g_ed_len) {
                char nxt_a[24];
                format_char_spoken(g_ed_buf_w[g_ed_cur], nxt_a, sizeof(nxt_a));
                update_snprintf(g_ed_speak_buf, sizeof(g_ed_speak_buf), "Deleted %s, %s", del_a, nxt_a);
            } else {
                update_snprintf(g_ed_speak_buf, sizeof(g_ed_speak_buf), "Deleted %s, end", del_a);
            }
            ed_speak_ascii(g_ed_speak_buf);
        } else {
            fw_geal_beep(8);
        }
        return;
    }

    case DM5_KEY_F2:
        /* Insert space at cursor */
        fw_geal_stop_timer(2);
        g_ed_err[0] = '\0';
        if (g_ed_len >= g_ed_max_chars) {
            if (fw_is_voice_guide_on()) {
                ed_speak_ascii("Full");
            } else {
                fw_geal_beep(0x800);
            }
            return;
        }
        for (size_t i = g_ed_len + 1u; i > g_ed_cur; i--) {
            g_ed_buf_w[i] = g_ed_buf_w[i - 1u];
        }
        g_ed_buf_w[g_ed_cur] = ' ';
        g_ed_len++;
        ed_request_redraw();
        if (fw_is_voice_guide_on()) {
            ed_speak_ascii("Inserted space");
        } else {
            fw_geal_beep(2);
        }
        return;

    case DM5_KEY_F3:
        /* Cycle active character set */
        fw_geal_stop_timer(2);
        g_ed_err[0] = '\0';
        g_ed_set = (TextEditCharset)(((int)g_ed_set + 1) % 4);
        ed_request_redraw();
        if (fw_is_voice_guide_on()) {
            ed_speak_ascii(charset_spoken_name(g_ed_set));
        } else {
            fw_geal_beep(4);
        }
        return;

    case DM5_KEY_VOICE:
        fw_geal_stop_timer(2);
        if (fw_is_voice_guide_on()) {
            ed_speak_readback();
        }
        return;

    case DM5_KEY_OK: {
        fw_geal_stop_timer(2);
        g_ed_err[0] = '\0';
        ed_build_full_name();
        if (g_ed_cbs.on_commit) {
            int rc = g_ed_cbs.on_commit(g_ed_full_w, g_ed_err, sizeof(g_ed_err));
            if (rc != 0) {
                ed_request_redraw();
                if (fw_is_voice_guide_on()) {
                    ed_speak_ascii(g_ed_err[0] ? g_ed_err : "Invalid name");
                } else {
                    fw_geal_beep(0x800);
                }
            }
        } else {
            text_editor_close();
        }
        return;
    }

    case DM5_KEY_STOP: {
        void (*cancel_fn)(void) = g_ed_cbs.on_cancel;
        text_editor_close();
        if (cancel_fn) {
            cancel_fn();
        }
        return;
    }

    case DM5_KEY_REC:
        /* Ignore REC while typing so users cannot start recording accidentally */
        return;

    default:
        if (key >= 0x30u) {
            fw_default_sys_event(ev);
        }
        return;
    }
}

void text_editor_render(uint16_t *hdr_out, size_t hdr_sz,
                        uint16_t rows_out[TEXT_EDIT_MAX_ROWS][128],
                        int *row_count_out,
                        int *highlight_row_out) {
    dm5_ascii_to_utf16(hdr_out, hdr_sz, g_ed_title[0] ? g_ed_title : "Edit Text");

    /* Row 0: Horizontally scrolled text viewport with [c] cursor or [_] append slot */
    size_t total_slots = g_ed_len + 1u; /* include append slot at index g_ed_len */
    size_t win_start = 0;
    if (total_slots > TEXT_EDIT_VIEW_WIDTH) {
        size_t half = TEXT_EDIT_VIEW_WIDTH / 2u;
        if (g_ed_cur > half) {
            win_start = g_ed_cur - half;
        }
        if (win_start + TEXT_EDIT_VIEW_WIDTH > total_slots) {
            win_start = total_slots - TEXT_EDIT_VIEW_WIDTH;
        }
    }
    size_t win_end = win_start + TEXT_EDIT_VIEW_WIDTH;
    if (win_end > total_slots) win_end = total_slots;

    size_t p = 0;
    if (win_start > 0 && p + 1 < 126) {
        rows_out[0][p++] = '<';
    }
    for (size_t i = win_start; i < win_end && p + 4 < 126; i++) {
        uint16_t ch = (i < g_ed_len) ? g_ed_buf_w[i] : '_';
        if (i < g_ed_len && ch == ' ') ch = '_';
        if (i == g_ed_cur) {
            rows_out[0][p++] = '[';
            rows_out[0][p++] = ch;
            rows_out[0][p++] = ']';
        } else {
            rows_out[0][p++] = ch;
        }
    }
    if (win_end < total_slots && p + 1 < 126) {
        rows_out[0][p++] = '>';
    }
    rows_out[0][p] = 0;

    /* Row 1: Active char & charset readout (highlighted row) */
    char line_a[64];
    char ch_disp[16];
    if (g_ed_cur < g_ed_len) {
        format_char_display(g_ed_buf_w[g_ed_cur], ch_disp, sizeof(ch_disp));
    } else {
        update_snprintf(ch_disp, sizeof(ch_disp), "END");
    }
    update_snprintf(line_a, sizeof(line_a), "Char: %s  [%s]", ch_disp, charset_tag(g_ed_set));
    dm5_ascii_to_utf16(rows_out[1], 126, line_a);

    /* Rows 2-5: Compact hardware key legend */
    dm5_ascii_to_utf16(rows_out[2], 126, "L/R:Move  U/D:Char");
    dm5_ascii_to_utf16(rows_out[3], 126, "OK:Save  STOP:Cancel");
    dm5_ascii_to_utf16(rows_out[4], 126, "F1:Del  F2:Ins");
    dm5_ascii_to_utf16(rows_out[5], 126, "F3:Set  VOICE:Read");

    int count = 6;
    if (g_ed_err[0] != '\0') {
        dm5_ascii_to_utf16(rows_out[6], 126, g_ed_err);
        count = 7;
    }

    if (row_count_out) *row_count_out = count;
    if (highlight_row_out) *highlight_row_out = 1;
}

void text_editor_format_state(char *out, size_t out_sz) {
    dm5_utf16_to_ascii(g_ed_dbg_text, sizeof(g_ed_dbg_text), g_ed_buf_w);
    dm5_utf16_to_ascii(g_ed_dbg_suffix, sizeof(g_ed_dbg_suffix), g_ed_suffix_w);
    update_snprintf(
        out, out_sz,
        "editstate: active=%d cur=%u len=%u set=%s text=\"%s\" suffix=\"%s\" err=\"%s\" spoken=\"%s\"",
        g_ed_active,
        (unsigned)g_ed_cur,
        (unsigned)g_ed_len,
        charset_tag(g_ed_set),
        g_ed_dbg_text,
        g_ed_dbg_suffix,
        g_ed_err,
        g_ed_last_spoken);
}
