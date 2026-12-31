#include "folder_mode.h"

/* Stock PrefPlay.c (Settings -> Playback Menu) widget tables @ 0x30c9413c..0x30c9416b
 * 8 visible rows, stock has 8 items (indices 0..7); we append index 8 ("MP3 Decoder").
 */
#define PREF_PLAY_STOCK_COUNT 8
#define PREF_PLAY_TOTAL_COUNT 9
#define PREF_PLAY_MP3DEC_IDX  8

static const uint16_t g_pref_play_titles[8] = {
    0x30d3, 0x30d4, 0x30d5, 0x30d6, 0x30d7, 0x30d8, 0x30d9, 0x30da
};
static const uint16_t g_pref_play_vals[8] = {
    0x30db, 0x30dc, 0x30dd, 0x30de, 0x30df, 0x30e0, 0x30e1, 0x30e2
};
static const uint16_t g_pref_play_icons[8] = {
    0x5292, 0x5293, 0x5294, 0x5295, 0x5296, 0x5297, 0x5298, 0x5299
};

static uint16_t g_pref_play_title_w[32];
static uint16_t g_pref_play_val_w[24];
static int      g_on_pref_play = 0;

static void pref_play_commit_layer(void) {
    uint8_t *w = fw_geal_find_widget(DM5_PREF_PLAY_LIST_WIDGET);
    if (w) {
        int lid = *(int *)(w + 0x14);
        int16_t *linfo = (int16_t *)fw_geal_get_layer_by_id(lid);
        if (linfo) {
            fw_trgt_redraw(linfo[3]);
            return;
        }
    }
    fw_trgt_redraw(0);
}

static void pref_play_speak_mp3dec(int include_label) {
    Mp3DecoderPref pref = fmode_cfg_get_mp3_decoder();
    if (include_label) {
        fmode_tts_speak_ascii(pref == MP3_DEC_ROCKBOX
                                  ? "MP3 Decoder, Rockbox"
                                  : "MP3 Decoder, DSP");
    } else {
        fmode_tts_speak_ascii(pref == MP3_DEC_ROCKBOX ? "Rockbox" : "DSP");
    }
}

void fmode_pref_play_format_state(char *out, size_t out_sz) {
    Mp3DecoderPref pref = fmode_cfg_get_mp3_decoder();
    int cur = g_on_pref_play ? fw_geal_list_get_cursor(DM5_PREF_PLAY_LIST_WIDGET) : -1;
    int cnt = g_on_pref_play ? fw_geal_list_get_count(DM5_PREF_PLAY_LIST_WIDGET) : 0;
    update_snprintf(out, out_sz, "prefplay: active=%d cur=%d count=%d mp3dec=%s",
                    g_on_pref_play, cur, cnt,
                    (pref == MP3_DEC_ROCKBOX) ? "rockbox" : "dsp");
}

static int pref_play_item_enabled(int idx) {
    if (idx == PREF_PLAY_MP3DEC_IDX) {
        return 1;
    }
    return fw_pref_play_is_enabled(idx);
}

/* Replaces FUN_301a212e(idx): exact stock guide IDs for 0..7, 0 for custom item 8. */
__attribute__((used))
int hook_pref_play_get_guide_id(int idx) {
    static const uint16_t k_stock_guides[8] = {
        0x01b4, 0x01bd, 0x01c1, 0x01c7, 0x01c8, 0x01c9, 0x01ec, 0x0203
    };
    if (idx >= 0 && idx < 8) {
        return (int)k_stock_guides[idx];
    }
    return 0;
}

/* Replaces FUN_301a21c4(): renders the 8 visible rows, handling custom UTF-16 item 8 ("MP3 Decoder"). */
__attribute__((used))
void hook_pref_play_redraw(void) {
    int cursor = fw_geal_list_get_cursor(DM5_PREF_PLAY_LIST_WIDGET);
    int top = fw_geal_list_get_top(DM5_PREF_PLAY_LIST_WIDGET);
    int enc = fw_geal_get_text_enc();

    for (int row = 0; row < 8; row++) {
        int item_idx = top + row;
        int selected = (item_idx == cursor);
        uint16_t t_lbl = g_pref_play_titles[row];
        uint16_t v_lbl = g_pref_play_vals[row];
        uint16_t icon  = g_pref_play_icons[row];
        uint8_t *tw = fw_geal_find_widget(t_lbl);
        uint8_t *vw = fw_geal_find_widget(v_lbl);

        if (item_idx == PREF_PLAY_MP3DEC_IDX) {
            if (tw) tw[0x29] = 4; /* dynamic UTF-16 mode */
            dm5_ascii_to_utf16(g_pref_play_title_w, 32, "MP3 Decoder");
            fw_geal_set_label_enc(t_lbl, enc);
            fw_geal_norm_text(g_pref_play_title_w, g_pref_play_title_w, enc);
            fw_geal_set_label_utf16(t_lbl, g_pref_play_title_w);
            fw_geal_set_label_color(t_lbl, fw_geal_get_theme_color(selected ? 5 : 3), 1);

            fw_geal_widget_show(v_lbl, 2);
            if (vw) vw[0x29] = 4;
            Mp3DecoderPref pref = fmode_cfg_get_mp3_decoder();
            dm5_ascii_to_utf16(g_pref_play_val_w, 24,
                               (pref == MP3_DEC_ROCKBOX) ? "Rockbox" : "DSP");
            fw_geal_set_label_enc(v_lbl, enc);
            fw_geal_norm_text(g_pref_play_val_w, g_pref_play_val_w, enc);
            fw_geal_set_label_utf16(v_lbl, g_pref_play_val_w);
            fw_geal_set_label_color(v_lbl, fw_geal_get_theme_color(selected ? 9 : 7), 1);

            fw_geal_set_icon(icon, selected ? 2 : 1);
            continue;
        }

        /* Stock items 0..7: restore strid mode (3) on title/value labels */
        if (tw) tw[0x29] = 3;
        fw_geal_set_label_strid(t_lbl, item_idx + 1);

        int t_color_idx = selected ? 5 : (fw_pref_play_is_enabled(item_idx) ? 3 : 4);
        fw_geal_set_label_color(t_lbl, fw_geal_get_theme_color(t_color_idx), 1);

        int prm_str = fw_pref_play_get_prm_strid(item_idx);
        if (prm_str != 0) {
            fw_geal_widget_show(v_lbl, 2);
            if (vw) vw[0x29] = 3;
            fw_geal_set_label_strid2(v_lbl, prm_str);
            fw_geal_set_label_color(v_lbl, fw_geal_get_theme_color(selected ? 9 : 7), 1);
            fw_geal_set_icon(icon, selected ? 2 : 1);
        } else {
            fw_geal_widget_hide(v_lbl, 2);
            fw_geal_set_icon(icon, selected ? 4 : 3);
        }
    }
}

/* Callback table wrappers installed at 0x30c94120 */
__attribute__((used))
void hook_pref_play_on_enter(void) {
    g_on_pref_play = 1;
    fmode_cfg_load();
    fw_pref_play_on_enter();
    /* Stock on_enter adds 8 items (0..7); append our 9th item ("MP3 Decoder") */
    if (fw_geal_list_get_count(DM5_PREF_PLAY_LIST_WIDGET) < PREF_PLAY_TOTAL_COUNT) {
        fw_geal_list_add_item(DM5_PREF_PLAY_LIST_WIDGET);
    }
    hook_pref_play_redraw();
    pref_play_commit_layer();
}

__attribute__((used))
void hook_pref_play_on_exit(void) {
    g_on_pref_play = 0;
    fw_pref_play_on_exit();
}

__attribute__((used))
void hook_pref_play_on_event(int16_t *ev) {
    if (ev && ev[0] == DM5_EV_KEY && fw_geal_stage_get_submode() == 1) {
        uint16_t key = (uint16_t)ev[1];
        int cur = fw_geal_list_get_cursor(DM5_PREF_PLAY_LIST_WIDGET);

        /* OK or RIGHT on item 8 toggles DSP <-> Rockbox directly and saves to dm5mod.cfg */
        if ((key == DM5_KEY_OK || key == DM5_KEY_RIGHT) && cur == PREF_PLAY_MP3DEC_IDX) {
            Mp3DecoderPref next = (fmode_cfg_get_mp3_decoder() == MP3_DEC_ROCKBOX)
                                      ? MP3_DEC_DSP
                                      : MP3_DEC_ROCKBOX;
            fmode_cfg_set_mp3_decoder(next);
            hook_pref_play_redraw();
            pref_play_commit_layer();
            if (fw_is_voice_guide_on()) {
                pref_play_speak_mp3dec(0);
            } else {
                fw_geal_beep(2);
            }
            return;
        }

        /* Intercept UP/DOWN landing on item 8 so Voice Guidance speaks cleanly */
        if (key == DM5_KEY_UP || key == DM5_KEY_DOWN ||
            key == DM5_KEY_UP_REP || key == DM5_KEY_DOWN_REP) {
            int is_rep = (key == DM5_KEY_UP_REP || key == DM5_KEY_DOWN_REP);
            if (is_rep && (*(int *)(ev + 2) != 1)) {
                fw_pref_play_on_event(ev);
                return;
            }
            int going_up = (key == DM5_KEY_UP || key == DM5_KEY_UP_REP);
            int dir = going_up ? -1 : 1;
            int next_cur = cur;
            for (int step = 0; step < PREF_PLAY_TOTAL_COUNT; step++) {
                next_cur += dir;
                if (next_cur < 0) next_cur = PREF_PLAY_TOTAL_COUNT - 1;
                else if (next_cur >= PREF_PLAY_TOTAL_COUNT) next_cur = 0;
                if (pref_play_item_enabled(next_cur)) break;
            }
            if (next_cur == PREF_PLAY_MP3DEC_IDX) {
                if (!is_rep) {
                    fw_geal_reset_repeat();
                }
                fw_geal_list_move_cursor(DM5_PREF_PLAY_LIST_WIDGET, going_up ? 1 : 2);
                /* Ensure cursor actually landed on item 8 even if skipping disabled items */
                fw_geal_list_set_cursor(DM5_PREF_PLAY_LIST_WIDGET, PREF_PLAY_MP3DEC_IDX);
                fw_geal_list_set_top(DM5_PREF_PLAY_LIST_WIDGET, PREF_PLAY_MP3DEC_IDX - 7);
                hook_pref_play_redraw();
                pref_play_commit_layer();
                if (!is_rep) {
                    if (fw_is_voice_guide_on()) {
                        pref_play_speak_mp3dec(1);
                    } else {
                        fw_geal_beep(going_up ? 1 : 8);
                    }
                }
                return;
            }
        }
    }
    fw_pref_play_on_event(ev);
}

__attribute__((used))
int hook_pref_play_on_stage_msg(int msg, int a1, int a2, int a3) {
    return fw_pref_play_on_stage_msg(msg, a1, a2, a3);
}
