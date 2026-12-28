#include "folder_mode.h"

int g_folder_mode_active = 0;
int g_returning_from_folder_mode = 0;
int g_on_home_screen = 0;

/* Stock Home.c widget tables inside 0x30c8e8b4 */
static const uint16_t g_home_labels[7] = {
    0x3002, 0x3003, 0x3004, 0x3005, 0x3006, 0x3007, 0x3008
};
static const uint16_t g_home_icons[7][2] = {
    { 0x501a, 0x501b },
    { 0x501c, 0x501d },
    { 0x501e, 0x501f },
    { 0x5020, 0x5021 },
    { 0x5022, 0x5023 },
    { 0x5024, 0x5025 },
    { 0x5026, 0x5027 },
};

static uint16_t g_home_folder_label_w[32];

/* Replaces FUN_301b7bc8(): adds 1 entry ("Folder Mode") to both Standard & Simple Mode. */
__attribute__((used))
int hook_home_get_count(void) {
    uint32_t model = fw_get_model_code();
    int simple = fw_is_simple_mode();
    if (model == 0x241u) {
        return simple ? 5 : 7; /* DM-3/4: stock 4/6 + 1 */
    }
    return simple ? 7 : 8;     /* DM-5: stock 6 (Simple) / 7 (Standard) + 1 */
}

int home_folder_idx(void) {
    return hook_home_get_count() - 1;
}

/* Replaces FUN_301b7b22(idx): returns stock guide.xml IDs for stock items and 0 for Folder Mode. */
__attribute__((used))
int hook_home_get_guide_id(uint32_t idx) {
    static const uint16_t dm5_std[7]  = { 0x262, 0x263, 0x264, 0x265, 0x266, 0x267, 0x268 };
    static const uint16_t dm5_simp[6] = { 0x262, 0x263, 0x270, 0x273, 0x267, 0x268 };
    static const uint16_t dm3_std[6]  = { 0x262, 0x263, 0x264, 0x265, 0x267, 0x268 };
    static const uint16_t dm3_simp[4] = { 0x262, 0x263, 0x267, 0x268 };

    uint32_t model = fw_get_model_code();
    int simple = fw_is_simple_mode();
    if (model == 0x241u) {
        if (simple) return (idx < 4) ? dm3_simp[idx] : 0;
        return (idx < 6) ? dm3_std[idx] : 0;
    }
    if (simple) return (idx < 6) ? dm5_simp[idx] : 0;
    return (idx < 7) ? dm5_std[idx] : 0;
}

/* Replaces FUN_301b7cb8(): fixes the 7-row viewport clamp bug and draws "Folder Mode". */
__attribute__((used))
void hook_home_redraw(void) {
    int cursor = fw_geal_list_get_cursor(DM5_HOME_LIST_WIDGET);
    int top = fw_geal_list_get_top(DM5_HOME_LIST_WIDGET);
    int total = hook_home_get_count();
    int vis = (total < 7) ? total : 7;
    int folder_idx = total - 1;
    int enc = fw_geal_get_text_enc();

    for (int row = 0; row < vis; row++) {
        int item_idx = row + top;
        int selected = (item_idx == cursor);
        uint16_t lbl = g_home_labels[row];
        uint16_t icon_unsel = g_home_icons[row][0];
        uint16_t icon_sel   = g_home_icons[row][1];
        uint16_t active_icon = selected ? icon_sel : icon_unsel;

        if (selected) {
            fw_geal_widget_hide(icon_unsel, 2);
            fw_geal_widget_show(icon_sel, 2);
        } else {
            fw_geal_widget_show(icon_unsel, 2);
            fw_geal_widget_hide(icon_sel, 2);
        }

        uint8_t *w = fw_geal_find_widget(lbl);
        if (item_idx == folder_idx) {
            /* Reuse icon ID 1 (Recorder/Folder) and switch label widget to dynamic UTF-16 mode (4) */
            fw_geal_set_icon(active_icon, 1);
            if (w) w[0x29] = 4;
            dm5_ascii_to_utf16(g_home_folder_label_w, 32, "Folder Mode");
            fw_geal_set_label_enc(lbl, enc);
            fw_geal_norm_text(g_home_folder_label_w, g_home_folder_label_w, enc);
            fw_geal_set_label_utf16(lbl, g_home_folder_label_w);
        } else {
            int item_id = fw_home_get_item_id(item_idx);
            fw_geal_set_icon(active_icon, item_id);
            if (w) w[0x29] = 3;
            fw_geal_set_label_strid(lbl, item_id);
        }

        uint32_t col = fw_geal_get_theme_color(selected ? 5 : 3);
        fw_geal_set_label_color(lbl, col, 1);
    }
}

void home_launch_folder_mode(void) {
    g_folder_mode_active = 1;
    g_returning_from_folder_mode = 0;
    fw_geal_beep(2);
    int ctx = fw_get_stage_ctx(7);
    fw_change_stage_wrap(ctx, DM5_STAGE_PICTURE_BROWSER, 1);
}

static void home_redraw_commit(void) {
    int16_t *layer_info = (int16_t *)fw_geal_get_layer_info(6);
    if (layer_info) {
        fw_trgt_redraw(layer_info[3]);
    }
    fw_trgt_redraw(0);
}

/* Callback table wrappers installed at 0x30c8e8b4 */
__attribute__((used))
void hook_home_on_enter(void) {
    g_folder_mode_active = 0;
    g_on_home_screen = 1;
    fw_home_on_enter();
    if (g_returning_from_folder_mode) {
        int idx = home_folder_idx();
        g_returning_from_folder_mode = 0;
        fw_geal_list_set_cursor(DM5_HOME_LIST_WIDGET, idx);
        if (idx >= 7) {
            fw_geal_list_set_top(DM5_HOME_LIST_WIDGET, idx - 6);
        }
        hook_home_redraw();
        home_redraw_commit();
        fmode_tts_speak_ascii("Folder Mode");
    }
}

__attribute__((used))
void hook_home_on_exit(void) {
    g_on_home_screen = 0;
    fw_home_on_exit();
}

__attribute__((used))
void hook_home_on_event(int16_t *ev) {
    if (ev && ev[0] == DM5_EV_KEY && fw_geal_stage_get_submode() == 1) {
        uint16_t key = (uint16_t)ev[1];
        int cursor = fw_geal_list_get_cursor(DM5_HOME_LIST_WIDGET);
        int folder_idx = home_folder_idx();

        /* Intercept OK or RIGHT on Folder Mode before stock switch hits assert */
        if ((key == DM5_KEY_OK || key == DM5_KEY_RIGHT) && cursor == folder_idx) {
            home_launch_folder_mode();
            return;
        }

        /* Handle UP/DOWN landing on Folder Mode cleanly (no spurious beep when Voice Guide is ON) */
        if (key == DM5_KEY_UP || key == DM5_KEY_DOWN ||
            key == DM5_KEY_UP_REP || key == DM5_KEY_DOWN_REP) {
            int is_rep = (key == DM5_KEY_UP_REP || key == DM5_KEY_DOWN_REP);
            if (is_rep && (*(int *)(ev + 2) != 1)) {
                fw_home_on_event(ev);
                return;
            }
            int total = hook_home_get_count();
            int going_up = (key == DM5_KEY_UP || key == DM5_KEY_UP_REP);
            int next_cur = going_up
                               ? ((cursor == 0) ? (total - 1) : (cursor - 1))
                               : ((cursor + 1 >= total) ? 0 : (cursor + 1));
            if (next_cur == folder_idx) {
                if (!is_rep) {
                    fw_geal_reset_repeat();
                }
                fw_geal_list_move_cursor(DM5_HOME_LIST_WIDGET, going_up ? 1 : 2);
                hook_home_redraw();
                home_redraw_commit();
                if (!is_rep) {
                    if (fw_is_voice_guide_on()) {
                        fmode_tts_speak_ascii("Folder Mode");
                    } else {
                        fw_geal_beep(going_up ? 1 : 8);
                    }
                }
                return;
            }
            fw_home_on_event(ev);
            return;
        }
    }
    fw_home_on_event(ev);
}

__attribute__((used))
int hook_home_on_stage_msg(int msg, int a1, int a2, int a3) {
    return fw_home_on_stage_msg(msg, a1, a2, a3);
}
