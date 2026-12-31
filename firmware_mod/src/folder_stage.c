#include "folder_mode.h"

/* Stage 0x0E (PictureBrowser) native 10-row layout widget IDs (verified from 0x30c9cef8) */
static const uint16_t g_row_labels[10] = {
    0x3058, 0x3059, 0x305a, 0x305b, 0x305c,
    0x305d, 0x305e, 0x305f, 0x3060, 0x3061
};
static const uint16_t g_row_icons[10][2] = {
    { 0x51eb, 0x51f5 }, { 0x51ec, 0x51f6 }, { 0x51ed, 0x51f7 }, { 0x51ee, 0x51f8 }, { 0x51ef, 0x51f9 },
    { 0x51f0, 0x51fa }, { 0x51f1, 0x51fb }, { 0x51f2, 0x51fc }, { 0x51f3, 0x51fd }, { 0x51f4, 0x51fe },
};

static FolderModeState g_state = FMODE_STATE_BROWSE;
static int             g_browse_cursor = 0;
static int             g_delete_target_idx = -1;
static int             g_rename_target_idx = -1;
static uint16_t        g_rename_suffix_w[16];
static int             g_ctx_from_playback = 0;
static uint16_t        g_active_file_path_w[FMODE_MAX_PATH];
static uint16_t        g_active_file_name_w[FMODE_MAX_NAME];
static uint16_t        g_seek_probe_path_w[FMODE_MAX_PATH];

/* Hold LEFT/RIGHT seek state (live cue/review when playing, silent scrub when paused) */
static int             g_seek_dir = 0;       /* 0=idle, -1=REW, +1=FF */
static uint32_t        g_seek_tick_cnt = 0;  /* 60 ms repeat tick counter */
static uint32_t        g_seek_jump_cnt = 0;  /* acceleration step counter */
static uint32_t        g_seek_pos_ms = 0;    /* active scrub/cue target timestamp */
static int             g_seek_hit_bound = 0; /* 1 after boundary beep at start/end */

/* Called from hook_key_poll_get_stage (FUN_301a9ea2 @ 0x301a9eb2):
 * Returns stock Stage 0x0A (10) during Folder Mode playback (PLAYING or PLAY_PAUSED)
 * so KEYCNT defers LEFT/RIGHT taps until key-up and emits 0x11/0x12 hold/repeat/release
 * events without first firing DM5_KEY_LEFT / DM5_KEY_RIGHT.
 */
__attribute__((used))
uint32_t fmode_key_poll_stage_id(void) {
    uint16_t st = *(volatile uint16_t *)0x30dabd84;
    if (g_folder_mode_active && st == DM5_STAGE_PICTURE_BROWSER &&
        (g_state == FMODE_STATE_PLAYING || g_state == FMODE_STATE_PLAY_PAUSED)) {
        return 10u;
    }
    return (uint32_t)st;
}

static void clear_seek_state(void) {
    g_seek_dir = 0;
    g_seek_tick_cnt = 0;
    g_seek_jump_cnt = 0;
    g_seek_hit_bound = 0;
    fmode_play_set_seek_mode(0);
}

/* Static UI scratch buffers in .bss */
static uint16_t        g_hdr_buf_w[160];
static uint16_t        g_row_buf_w[10][128];
static uint16_t        g_edit_rows_w[TEXT_EDIT_MAX_ROWS][128];
static char            g_msg_buf[160];

/* Context Menu items */
#define BROWSE_CTX_COUNT 6
static const char *get_browse_ctx_label(int idx) {
    switch (idx) {
    case 0: return "New Folder";
    case 1: return "Rename";
    case 2: return "Switch Drive";
    case 3: return "Storage Info";
    case 4: return (fmode_cfg_get_mp3_decoder() == MP3_DEC_ROCKBOX)
                       ? "MP3 Decoder: Rockbox"
                       : "MP3 Decoder: DSP";
    default: return "Cancel";
    }
}
static const char *g_play_ctx_items[2] = {
    "File Info",
    "Cancel",
};

FolderModeState fmode_get_state(void) {
    return g_state;
}

static void stage_redraw_commit(void) {
    int16_t *layer_info = (int16_t *)fw_geal_get_layer_info(0x17);
    if (layer_info) {
        fw_trgt_redraw(layer_info[3]);
    }
    fw_trgt_redraw(0);
}

static void set_header_utf16(const uint16_t *text_w) {
    int enc = fw_geal_get_text_enc();
    dm5_utf16_copy(g_hdr_buf_w, 158, text_w);
    fw_geal_set_label_enc(DM5_PICT_HEADER_WIDGET, enc);
    fw_geal_norm_text(g_hdr_buf_w, g_hdr_buf_w, enc);
    fw_geal_set_label_align(DM5_PICT_HEADER_WIDGET, 4);
    fw_geal_set_label_utf16(DM5_PICT_HEADER_WIDGET, g_hdr_buf_w);
    fw_geal_set_label_color(DM5_PICT_HEADER_WIDGET, fw_geal_get_theme_color(2), 1);
}

static void set_header_ascii(const char *text) {
    dm5_ascii_to_utf16(g_hdr_buf_w, 158, text);
    set_header_utf16(g_hdr_buf_w);
}

static void update_softkeys(void) {
    if (g_state == FMODE_STATE_BROWSE) {
        fw_geal_set_softkey_strid(DM5_SOFTKEY_F1, DM5_STR_SOFTKEY_HOME);
        fw_geal_set_softkey_strid(DM5_SOFTKEY_F2, DM5_STR_SOFTKEY_ERASE);
        fw_geal_set_softkey_strid(DM5_SOFTKEY_F3, DM5_STR_SOFTKEY_MENU);
        fw_geal_widget_show(DM5_SOFTKEY_F1, 3);
        if (fs_browser_depth() > 0 && fs_browser_count() > 0) {
            fw_geal_widget_show(DM5_SOFTKEY_F2, 3);
        } else {
            fw_geal_widget_hide(DM5_SOFTKEY_F2, 2);
        }
        fw_geal_widget_show(DM5_SOFTKEY_F3, 3);
    } else if (g_state == FMODE_STATE_PLAYING || g_state == FMODE_STATE_PLAY_PAUSED ||
               g_state == FMODE_STATE_PLAY_STOPPED) {
        fw_geal_set_softkey_strid(DM5_SOFTKEY_F1, DM5_STR_SOFTKEY_LIST);
        fw_geal_set_softkey_strid(DM5_SOFTKEY_F2, DM5_STR_SOFTKEY_ERASE);
        fw_geal_set_softkey_strid(DM5_SOFTKEY_F3, DM5_STR_SOFTKEY_MENU);
        fw_geal_widget_show(DM5_SOFTKEY_F1, 3);
        if (g_state == FMODE_STATE_PLAY_STOPPED) {
            fw_geal_widget_show(DM5_SOFTKEY_F2, 3);
        } else {
            fw_geal_widget_hide(DM5_SOFTKEY_F2, 2);
        }
        fw_geal_widget_show(DM5_SOFTKEY_F3, 3);
    } else {
        fw_geal_widget_hide(DM5_SOFTKEY_F1, 2);
        fw_geal_widget_hide(DM5_SOFTKEY_F2, 2);
        fw_geal_widget_hide(DM5_SOFTKEY_F3, 2);
    }
}

static void configure_list_widget(int count, int cursor) {
    fw_geal_list_clear(DM5_PICT_LIST_WIDGET);
    fw_geal_set_list_color(DM5_PICT_LIST_WIDGET, fw_geal_get_theme_color(6), 1);
    for (int i = 0; i < count; i++) {
        fw_geal_list_add_item(DM5_PICT_LIST_WIDGET);
    }
    int vis = (count < 10) ? count : 10;
    for (int i = 0; i < vis; i++) {
        fw_geal_widget_show(g_row_labels[i], 2);
        fw_geal_widget_hide(g_row_icons[i][0], 2);
        fw_geal_widget_hide(g_row_icons[i][1], 2);
    }
    for (int i = vis; i < 10; i++) {
        fw_geal_widget_hide(g_row_labels[i], 2);
        fw_geal_widget_hide(g_row_icons[i][0], 2);
        fw_geal_widget_hide(g_row_icons[i][1], 2);
    }
    if (count > 0) {
        if (cursor < 0) cursor = 0;
        if (cursor >= count) cursor = count - 1;
        fw_geal_list_set_cursor(DM5_PICT_LIST_WIDGET, cursor);
        int top = (cursor >= 10) ? (cursor - 9) : 0;
        fw_geal_list_set_top(DM5_PICT_LIST_WIDGET, top);
    }
}

static void render_row(int row, const uint16_t *text_w, int selected, int show_folder_icon) {
    int enc = fw_geal_get_text_enc();
    uint16_t lbl = g_row_labels[row];
    g_row_buf_w[row][0] = 0;
    if (show_folder_icon) {
        dm5_utf16_append_ascii(g_row_buf_w[row], 126, "[DIR] ");
    }
    dm5_utf16_append(g_row_buf_w[row], 126, text_w);
    fw_geal_set_label_scroll(lbl, 0);
    fw_geal_set_label_enc(lbl, enc);
    fw_geal_norm_text(g_row_buf_w[row], g_row_buf_w[row], enc);
    fw_geal_set_label_utf16(lbl, g_row_buf_w[row]);
    fw_geal_set_label_color(lbl, fw_geal_get_theme_color(selected ? 5 : 3), 1);

    fw_geal_widget_hide(g_row_icons[row][0], 2);
    fw_geal_widget_hide(g_row_icons[row][1], 2);
}

static void render_screen(void) {
    update_softkeys();

    if (g_state == FMODE_STATE_BROWSE) {
        if (fs_browser_depth() == 0) {
            set_header_ascii("Folder Mode");
        } else {
            set_header_utf16(fs_browser_cur_dir_w());
        }

        int count = fs_browser_count();
        if (count == 0) {
            configure_list_widget(1, 0);
            uint16_t empty_w[32];
            dm5_ascii_to_utf16(empty_w, 32, "(Empty folder)");
            render_row(0, empty_w, 0, 0);
        } else {
            int cur = fw_geal_list_get_cursor(DM5_PICT_LIST_WIDGET);
            int top = fw_geal_list_get_top(DM5_PICT_LIST_WIDGET);
            int vis = (count < 10) ? count : 10;
            for (int r = 0; r < vis; r++) {
                int idx = top + r;
                const FolderEntry *e = fs_browser_entry(idx);
                if (!e) break;
                render_row(r, e->name_w, idx == cur, e->is_dir);
            }
        }
    } else if (g_state == FMODE_STATE_CONTEXT_MENU) {
        set_header_ascii("Context Menu");
        int count = g_ctx_from_playback ? 2 : BROWSE_CTX_COUNT;
        int cur = fw_geal_list_get_cursor(DM5_PICT_LIST_WIDGET);
        for (int r = 0; r < count; r++) {
            uint16_t tmp[48];
            const char *lbl = g_ctx_from_playback ? g_play_ctx_items[r] : get_browse_ctx_label(r);
            dm5_ascii_to_utf16(tmp, 48, lbl);
            render_row(r, tmp, r == cur, 0);
        }
    } else if (g_state == FMODE_STATE_TEXT_EDIT) {
        int count = 0;
        int hi = 1;
        text_editor_render(g_hdr_buf_w, 158, g_edit_rows_w, &count, &hi);
        set_header_utf16(g_hdr_buf_w);
        configure_list_widget(count, hi);
        for (int r = 0; r < count; r++) {
            render_row(r, g_edit_rows_w[r], r == hi, 0);
        }
    } else if (g_state == FMODE_STATE_CONFIRM_DELETE) {
        set_header_ascii("Confirm Erase");
        const FolderEntry *e = fs_browser_entry(g_delete_target_idx);
        uint16_t line0[128], line1[48], line2[48];
        if (e) {
            dm5_ascii_to_utf16(line0, 128, "Erase: ");
            dm5_utf16_append(line0, 128, e->name_w);
        } else {
            dm5_ascii_to_utf16(line0, 128, "Erase selected item?");
        }
        dm5_ascii_to_utf16(line1, 48, "OK = Erase");
        dm5_ascii_to_utf16(line2, 48, "STOP = Cancel");
        render_row(0, line0, 0, 0);
        render_row(1, line1, 1, 0);
        render_row(2, line2, 0, 0);
    } else if (g_state == FMODE_STATE_PLAYING || g_state == FMODE_STATE_PLAY_PAUSED ||
               g_state == FMODE_STATE_PLAY_STOPPED) {
        int vol = fmode_play_get_volume();
        if (g_seek_dir != 0) {
            uint32_t sec = g_seek_pos_ms / 1000u;
            uint32_t dur_sec = fmode_play_duration_ms() / 1000u;
            const char *tag = (g_seek_dir > 0) ? "FF" : "REW";
            if (dur_sec > 0u) {
                update_snprintf(g_msg_buf, sizeof(g_msg_buf), "%s %02u:%02u / %02u:%02u",
                                tag, (unsigned)(sec / 60u), (unsigned)(sec % 60u),
                                (unsigned)(dur_sec / 60u), (unsigned)(dur_sec % 60u));
            } else {
                update_snprintf(g_msg_buf, sizeof(g_msg_buf), "%s %02u:%02u VOL %02d",
                                tag, (unsigned)(sec / 60u), (unsigned)(sec % 60u), vol);
            }
        } else {
            uint32_t sec = fmode_play_elapsed_sec();
            const char *tag = (g_state == FMODE_STATE_PLAYING) ? "PLAY" :
                              (g_state == FMODE_STATE_PLAY_PAUSED) ? "PAUSE" : "STOP";
            update_snprintf(g_msg_buf, sizeof(g_msg_buf), "%s %02u:%02u VOL %02d",
                            tag, (unsigned)(sec / 60u), (unsigned)(sec % 60u), vol);
        }
        set_header_ascii(g_msg_buf);
        uint16_t hint[64];
        render_row(0, g_active_file_name_w, 1, 0);
        dm5_ascii_to_utf16(hint, 64, "UP/DN:Vol L/R:Track/Seek");
        render_row(1, hint, 0, 0);
        dm5_ascii_to_utf16(hint, 64, "OK:Play/Pause  F1:List");
        render_row(2, hint, 0, 0);
    } else if (g_state == FMODE_STATE_RECORDING || g_state == FMODE_STATE_REC_PAUSED) {
        uint32_t sec = fmode_rec_elapsed_sec();
        const char *tag = (g_state == FMODE_STATE_RECORDING) ? "REC" : "REC PAUSE";
        update_snprintf(g_msg_buf, sizeof(g_msg_buf), "%s %02u:%02u",
                        tag, (unsigned)(sec / 60u), (unsigned)(sec % 60u));
        set_header_ascii(g_msg_buf);
        uint16_t hint[64];
        render_row(0, fs_browser_cur_dir_w(), 1, 1);
        dm5_ascii_to_utf16(hint, 64, "REC:Pause/Resume");
        render_row(1, hint, 0, 0);
        dm5_ascii_to_utf16(hint, 64, "STOP:Save & Stop");
        render_row(2, hint, 0, 0);
    }

    stage_redraw_commit();
}

static void announce_focused_browse_item(void) {
    int count = fs_browser_count();
    if (count == 0) {
        fmode_tts_speak_ascii("Empty folder");
        return;
    }
    int cur = fw_geal_list_get_cursor(DM5_PICT_LIST_WIDGET);
    const FolderEntry *e = fs_browser_entry(cur);
    if (!e) return;
    if (e->is_drive) {
        fmode_tts_speak_utf16(e->name_w);
    } else if (e->is_dir) {
        fmode_tts_speak_prefix_utf16("Folder ", e->name_w);
    } else {
        fmode_tts_speak_utf16(e->name_w);
    }
}

static void enter_browse_state(int target_cursor, int announce_dir) {
    g_state = FMODE_STATE_BROWSE;
    int count = fs_browser_count();
    if (count > 0) {
        if (target_cursor < 0) target_cursor = 0;
        if (target_cursor >= count) target_cursor = count - 1;
        g_browse_cursor = target_cursor;
        configure_list_widget(count, target_cursor);
    } else {
        g_browse_cursor = 0;
        configure_list_widget(1, 0);
    }
    render_screen();

    if (announce_dir) {
        if (fs_browser_depth() == 0) {
            const FolderEntry *e = fs_browser_entry(g_browse_cursor);
            if (e) {
                fmode_tts_speak_prefix_utf16("Folder Mode, ", e->name_w);
            } else {
                fmode_tts_speak_ascii("Folder Mode");
            }
        } else if (count == 0) {
            fmode_tts_speak_ascii("Empty folder");
        } else {
            announce_focused_browse_item();
        }
    }
}

static void return_to_main_menu(void) {
    fmode_force_stop_media();
    fs_browser_save_config();
    g_folder_mode_active = 0;
    g_returning_from_folder_mode = 1;
    fw_geal_beep(8);
    int ctx = fw_get_stage_ctx(7);
    fw_change_stage_wrap(ctx, DM5_STAGE_HOME, 1);
}

void fmode_force_stop_media(void) {
    clear_seek_state();
    if (fmode_play_is_active()) {
        fmode_play_stop();
    }
    if (fmode_rec_is_active()) {
        uint16_t dummy[32];
        fmode_rec_stop(dummy, 32);
    }
    dm5_set_led(DM5_LED_PLAY_PIN, 0);
    dm5_set_led(DM5_LED_REC_PIN, 0);
}

static void open_context_menu(int from_playback) {
    g_ctx_from_playback = from_playback;
    g_state = FMODE_STATE_CONTEXT_MENU;
    int count = from_playback ? 2 : BROWSE_CTX_COUNT;
    configure_list_widget(count, 0);
    render_screen();
    fmode_tts_speak_ascii(from_playback ? g_play_ctx_items[0] : get_browse_ctx_label(0));
}

static void editor_on_redraw(void) {
    if (g_state == FMODE_STATE_TEXT_EDIT) {
        render_screen();
    }
}

static void editor_on_cancel(void) {
    fw_geal_beep(8);
    enter_browse_state(g_browse_cursor, 0);
    fmode_tts_speak_ascii("Cancelled");
}

static int editor_commit_new_folder(const uint16_t *full_name_w, char *err_msg, size_t err_sz) {
    int new_idx = 0;
    int rc = fs_browser_create_folder(full_name_w, &new_idx, err_msg, err_sz);
    if (rc != 0) {
        return rc;
    }
    text_editor_close();
    fw_geal_beep(2);
    enter_browse_state(new_idx, 0);
    const FolderEntry *e = fs_browser_entry(new_idx);
    if (e) {
        fmode_tts_speak_prefix_utf16("Created folder ", e->name_w);
    } else {
        fmode_tts_speak_ascii("Folder created");
    }
    return 0;
}

static int editor_commit_rename(const uint16_t *full_name_w, char *err_msg, size_t err_sz) {
    /* Guard against empty audio-file stem when preserving extension suffix */
    if (g_rename_suffix_w[0] != 0) {
        size_t full_len = dm5_utf16_len(full_name_w);
        size_t suf_len = dm5_utf16_len(g_rename_suffix_w);
        if (full_len <= suf_len) {
            update_snprintf(err_msg, err_sz, "Name cannot be empty");
            return -1;
        }
    }
    int new_idx = 0;
    int rc = fs_browser_rename_entry(g_rename_target_idx, full_name_w, &new_idx, err_msg, err_sz);
    if (rc != 0) {
        return rc;
    }
    text_editor_close();
    fw_geal_beep(2);
    enter_browse_state(new_idx, 0);
    const FolderEntry *e = fs_browser_entry(new_idx);
    if (e) {
        fmode_tts_speak_prefix_utf16("Renamed to ", e->name_w);
    } else {
        fmode_tts_speak_ascii("Renamed");
    }
    return 0;
}

static const TextEditCallbacks k_new_folder_cbs = {
    editor_commit_new_folder,
    editor_on_cancel,
    editor_on_redraw,
};

static const TextEditCallbacks k_rename_cbs = {
    editor_commit_rename,
    editor_on_cancel,
    editor_on_redraw,
};

static void open_new_folder_editor(void) {
    if (fs_browser_depth() == 0) {
        enter_browse_state(g_browse_cursor, 0);
        fmode_tts_speak_ascii("Select a drive first");
        return;
    }
    g_rename_suffix_w[0] = 0;
    g_state = FMODE_STATE_TEXT_EDIT;
    text_editor_open("New Folder", NULL, NULL, FMODE_MAX_NAME - 1u,
                     TEXT_EDIT_SET_LOWER, &k_new_folder_cbs);
}

static void open_rename_editor(int target_idx) {
    if (fs_browser_depth() == 0) {
        enter_browse_state(g_browse_cursor, 0);
        fmode_tts_speak_ascii("Cannot rename drive");
        return;
    }
    if (fs_browser_count() == 0) {
        enter_browse_state(0, 0);
        fmode_tts_speak_ascii("No item selected");
        return;
    }
    const FolderEntry *e = fs_browser_entry(target_idx);
    if (!e || e->is_drive) {
        enter_browse_state(g_browse_cursor, 0);
        fmode_tts_speak_ascii("Cannot rename drive");
        return;
    }

    uint16_t stem_w[FMODE_MAX_NAME];
    dm5_utf16_copy(stem_w, FMODE_MAX_NAME, e->name_w);
    g_rename_suffix_w[0] = 0;

    char title[48];
    if (!e->is_dir && e->audio_fmt != AUDIO_FMT_NONE) {
        size_t len = dm5_utf16_len(stem_w);
        size_t dot = len;
        for (size_t i = len; i > 0; i--) {
            if (stem_w[i - 1] == '.') {
                dot = i - 1;
                break;
            }
        }
        if (dot > 0 && dot < len && (len - dot) < 15u) {
            dm5_utf16_copy(g_rename_suffix_w, 16, stem_w + dot);
            stem_w[dot] = 0;
            char ext_a[16];
            dm5_utf16_to_ascii(ext_a, sizeof(ext_a), g_rename_suffix_w);
            update_snprintf(title, sizeof(title), "Rename (%s)", ext_a);
        } else {
            update_snprintf(title, sizeof(title), "Rename File");
        }
    } else {
        update_snprintf(title, sizeof(title), "Rename Folder");
    }

    size_t suf_len = dm5_utf16_len(g_rename_suffix_w);
    size_t max_stem = (FMODE_MAX_NAME - 1u > suf_len) ? (FMODE_MAX_NAME - 1u - suf_len) : 1u;

    g_rename_target_idx = target_idx;
    g_state = FMODE_STATE_TEXT_EDIT;
    text_editor_open(title, stem_w, g_rename_suffix_w, max_stem,
                     TEXT_EDIT_SET_LOWER, &k_rename_cbs);
}

static void open_delete_confirm(int target_idx) {
    const FolderEntry *e = fs_browser_entry(target_idx);
    if (fs_browser_depth() == 0 || !e || e->is_drive) {
        fw_geal_beep(0x800);
        fmode_tts_speak_ascii("Cannot erase drive");
        return;
    }
    g_delete_target_idx = target_idx;
    g_state = FMODE_STATE_CONFIRM_DELETE;
    configure_list_widget(3, 1);
    render_screen();
    fmode_tts_speak_prefix_utf16("Erase ", e->name_w);
}

static void start_playback_for_entry(int idx) {
    const FolderEntry *e = fs_browser_entry(idx);
    if (!e || e->is_dir) return;
    if (fs_browser_build_entry_path_w(idx, g_active_file_path_w, FMODE_MAX_PATH) != 0) {
        return;
    }
    dm5_utf16_copy(g_active_file_name_w, FMODE_MAX_NAME, e->name_w);
    g_browse_cursor = idx;

    int rc = fmode_play_start(g_active_file_path_w);
    if (rc != 0) {
        fw_geal_beep(0x800);
        fmode_tts_speak_ascii("Playback error");
        return;
    }
    g_state = FMODE_STATE_PLAYING;
    configure_list_widget(3, 0);
    render_screen();
}

static void start_recording_here(void) {
    if (fs_browser_depth() == 0) {
        fw_geal_beep(0x800);
        fmode_tts_speak_ascii("Select a folder first");
        return;
    }
    int rc = fmode_rec_start(
        fs_browser_cur_dir_w(),
        fs_browser_cur_dir_83(),
        fs_browser_drive_letter(),
        g_msg_buf,
        sizeof(g_msg_buf));
    if (rc != 0) {
        fw_geal_beep(0x800);
        fmode_tts_speak_ascii(g_msg_buf[0] ? g_msg_buf : "Recording error");
        return;
    }
    g_state = FMODE_STATE_RECORDING;
    configure_list_widget(3, 0);
    render_screen();
}

static void handle_browse_key(uint16_t key, int16_t *ev) {
    int count = fs_browser_count();
    switch (key) {
    case DM5_KEY_UP:
    case DM5_KEY_UP_REP:
        if (key == DM5_KEY_UP_REP && (*(int *)(ev + 2) != 1)) return;
        if (count > 0) {
            fw_geal_list_move_cursor(DM5_PICT_LIST_WIDGET, 1);
            g_browse_cursor = fw_geal_list_get_cursor(DM5_PICT_LIST_WIDGET);
            render_screen();
            if (key == DM5_KEY_UP) {
                if (fw_is_voice_guide_on()) {
                    announce_focused_browse_item();
                } else {
                    fw_geal_beep((g_browse_cursor == 0) ? 4 : 1);
                }
            }
        }
        return;

    case DM5_KEY_DOWN:
    case DM5_KEY_DOWN_REP:
        if (key == DM5_KEY_DOWN_REP && (*(int *)(ev + 2) != 1)) return;
        if (count > 0) {
            fw_geal_list_move_cursor(DM5_PICT_LIST_WIDGET, 2);
            g_browse_cursor = fw_geal_list_get_cursor(DM5_PICT_LIST_WIDGET);
            render_screen();
            if (key == DM5_KEY_DOWN) {
                if (fw_is_voice_guide_on()) {
                    announce_focused_browse_item();
                } else {
                    fw_geal_beep((g_browse_cursor == 0) ? 4 : 8);
                }
            }
        }
        return;

    case DM5_KEY_OK:
    case DM5_KEY_RIGHT:
        if (count > 0) {
            int cur = fw_geal_list_get_cursor(DM5_PICT_LIST_WIDGET);
            const FolderEntry *e = fs_browser_entry(cur);
            if (e && e->is_dir) {
                fw_geal_beep(2);
                if (fs_browser_enter_index(cur) == 0) {
                    enter_browse_state(0, 1);
                }
            } else if (e) {
                fw_geal_beep(2);
                start_playback_for_entry(cur);
            }
        }
        return;

    case DM5_KEY_LEFT:
    case DM5_KEY_STOP: {
        int prev_cur = 0;
        if (fs_browser_go_up(&prev_cur) == 0) {
            fw_geal_beep(8);
            enter_browse_state(prev_cur, 1);
        } else {
            return_to_main_menu();
        }
        return;
    }

    case DM5_KEY_F1:
        /* Native Recorder parity: F1 returns directly to Main Menu */
        return_to_main_menu();
        return;

    case DM5_KEY_F2:
        /* Native Recorder parity: F2 = Erase */
        if (count > 0) {
            open_delete_confirm(fw_geal_list_get_cursor(DM5_PICT_LIST_WIDGET));
        }
        return;

    case DM5_KEY_F3:
        /* Native Recorder parity: F3 = Context Menu */
        fw_geal_beep(4);
        open_context_menu(0);
        return;

    case DM5_KEY_REC:
        start_recording_here();
        return;

    default:
        fw_default_sys_event(ev);
        return;
    }
}

static void handle_context_menu_key(uint16_t key, int16_t *ev) {
    int count = g_ctx_from_playback ? 2 : BROWSE_CTX_COUNT;

    switch (key) {
    case DM5_KEY_UP:
    case DM5_KEY_UP_REP:
        if (key == DM5_KEY_UP_REP && (*(int *)(ev + 2) != 1)) return;
        fw_geal_list_move_cursor(DM5_PICT_LIST_WIDGET, 1);
        render_screen();
        if (key == DM5_KEY_UP) {
            if (fw_is_voice_guide_on()) {
                int cur = fw_geal_list_get_cursor(DM5_PICT_LIST_WIDGET);
                fmode_tts_speak_ascii(g_ctx_from_playback ? g_play_ctx_items[cur] : get_browse_ctx_label(cur));
            } else {
                fw_geal_beep(1);
            }
        }
        return;

    case DM5_KEY_DOWN:
    case DM5_KEY_DOWN_REP:
        if (key == DM5_KEY_DOWN_REP && (*(int *)(ev + 2) != 1)) return;
        fw_geal_list_move_cursor(DM5_PICT_LIST_WIDGET, 2);
        render_screen();
        if (key == DM5_KEY_DOWN) {
            if (fw_is_voice_guide_on()) {
                int cur = fw_geal_list_get_cursor(DM5_PICT_LIST_WIDGET);
                fmode_tts_speak_ascii(g_ctx_from_playback ? g_play_ctx_items[cur] : get_browse_ctx_label(cur));
            } else {
                fw_geal_beep(8);
            }
        }
        return;

    case DM5_KEY_OK:
    case DM5_KEY_RIGHT: {
        int sel = fw_geal_list_get_cursor(DM5_PICT_LIST_WIDGET);
        fw_geal_beep(2);
        if (g_ctx_from_playback) {
            g_state = fmode_play_is_active()
                          ? (fmode_play_is_paused() ? FMODE_STATE_PLAY_PAUSED : FMODE_STATE_PLAYING)
                          : FMODE_STATE_PLAY_STOPPED;
            configure_list_widget(3, 0);
            render_screen();
            if (sel == 0) {
                fmode_play_format_speech(g_msg_buf, sizeof(g_msg_buf));
                if (g_msg_buf[0]) {
                    fmode_tts_speak_ascii(g_msg_buf);
                } else {
                    fmode_tts_speak_utf16(g_active_file_name_w);
                }
            }
            return;
        }
        /* Browse Context Menu actions */
        if (sel == 0) {
            /* New Folder */
            open_new_folder_editor();
        } else if (sel == 1) {
            /* Rename */
            open_rename_editor(g_browse_cursor);
        } else if (sel == 2) {
            /* Switch Drive */
            fs_browser_go_drive_picker();
            enter_browse_state(0, 1);
        } else if (sel == 3) {
            /* Storage Info */
            fs_browser_format_storage_info(g_msg_buf, sizeof(g_msg_buf));
            enter_browse_state(g_browse_cursor, 0);
            fmode_tts_speak_ascii(g_msg_buf);
        } else if (sel == 4) {
            /* Toggle MP3 Decoder (DSP <-> Rockbox) */
            Mp3DecoderPref next = (fmode_cfg_get_mp3_decoder() == MP3_DEC_ROCKBOX)
                                      ? MP3_DEC_DSP
                                      : MP3_DEC_ROCKBOX;
            fmode_cfg_set_mp3_decoder(next);
            render_screen();
            fmode_tts_speak_ascii(next == MP3_DEC_ROCKBOX
                                      ? "MP3 Decoder, Rockbox"
                                      : "MP3 Decoder, DSP");
        } else {
            /* Cancel */
            enter_browse_state(g_browse_cursor, 0);
            fmode_tts_speak_ascii("Cancelled");
        }
        return;
    }

    case DM5_KEY_STOP:
    case DM5_KEY_LEFT:
    case DM5_KEY_F3:
        fw_geal_beep(8);
        if (g_ctx_from_playback) {
            g_state = fmode_play_is_active()
                          ? (fmode_play_is_paused() ? FMODE_STATE_PLAY_PAUSED : FMODE_STATE_PLAYING)
                          : FMODE_STATE_PLAY_STOPPED;
            configure_list_widget(3, 0);
            render_screen();
        } else {
            enter_browse_state(g_browse_cursor, 0);
            fmode_tts_speak_ascii("Cancelled");
        }
        return;

    default:
        (void)count;
        fw_default_sys_event(ev);
        return;
    }
}

static void handle_confirm_delete_key(uint16_t key, int16_t *ev) {
    if (key == DM5_KEY_OK) {
        int rc = fs_browser_delete_entry(g_delete_target_idx, g_msg_buf, sizeof(g_msg_buf));
        int next_cur = g_delete_target_idx;
        if (next_cur >= fs_browser_count() && next_cur > 0) next_cur--;
        enter_browse_state(next_cur, 0);
        if (rc == 0) {
            fw_geal_beep(2);
            fmode_tts_speak_ascii("Erased");
        } else {
            fw_geal_beep(0x800);
            fmode_tts_speak_ascii(g_msg_buf);
        }
        return;
    }
    if (key == DM5_KEY_STOP || key == DM5_KEY_LEFT || key == DM5_KEY_F1 || key == DM5_KEY_F2) {
        fw_geal_beep(8);
        enter_browse_state(g_browse_cursor, 0);
        fmode_tts_speak_ascii("Cancelled");
        return;
    }
    fw_default_sys_event(ev);
}

/* Stock DM-5 CD-player previous-track threshold (verified from FUN_301d9f60 uRam301da7d0 = 2000 ms) */
#define DM5_PREV_RESTART_THRESHOLD_MS 2000ull

static int find_adjacent_audio_entry(int cur_idx, int dir) {
    int count = fs_browser_count();
    if (count <= 0) return -1;
    if (cur_idx < 0 || cur_idx >= count) cur_idx = 0;

    int idx = cur_idx;
    for (int step = 0; step < count; step++) {
        idx += dir;
        if (idx < 0) idx = count - 1;
        else if (idx >= count) idx = 0;
        const FolderEntry *e = fs_browser_entry(idx);
        if (e && !e->is_dir && e->audio_fmt != AUDIO_FMT_NONE) {
            return idx;
        }
    }
    return -1;
}

static int find_neighbor_audio_entry(int cur_idx, int dir) {
    int count = fs_browser_count();
    if (count <= 0 || cur_idx < 0 || cur_idx >= count) return -1;

    for (int idx = cur_idx + dir; idx >= 0 && idx < count; idx += dir) {
        const FolderEntry *e = fs_browser_entry(idx);
        if (e && !e->is_dir && e->audio_fmt != AUDIO_FMT_NONE) {
            return idx;
        }
    }
    return -1;
}

static int switch_playback_track_at(int target_idx, int auto_play, int start_paused, uint32_t start_pos_ms) {
    const FolderEntry *e = fs_browser_entry(target_idx);
    if (!e || e->is_dir) return -1;
    if (fs_browser_build_entry_path_w(target_idx, g_active_file_path_w, FMODE_MAX_PATH) != 0) {
        return -1;
    }
    dm5_utf16_copy(g_active_file_name_w, FMODE_MAX_NAME, e->name_w);
    g_browse_cursor = target_idx;

    if (auto_play) {
        int rc = fmode_play_start_at(g_active_file_path_w, start_pos_ms);
        if (rc != 0) {
            clear_seek_state();
            g_state = FMODE_STATE_PLAY_STOPPED;
            render_screen();
            fw_geal_beep(0x800);
            fmode_tts_speak_ascii("Playback error");
            return rc;
        }
        if (start_paused) {
            fmode_play_toggle_pause();
            g_state = FMODE_STATE_PLAY_PAUSED;
        } else {
            g_state = FMODE_STATE_PLAYING;
            if (g_seek_dir != 0) {
                fmode_play_set_seek_mode(1);
            }
        }
        render_screen();
        return 0;
    } else {
        if (fmode_play_is_active()) {
            fmode_play_stop();
        }
        g_state = FMODE_STATE_PLAY_STOPPED;
        render_screen();
        if (fw_is_voice_guide_on()) {
            fmode_tts_speak_utf16(g_active_file_name_w);
        } else {
            fw_geal_beep(1);
        }
        return 0;
    }
}

static void switch_playback_track(int target_idx, int auto_play) {
    clear_seek_state();
    switch_playback_track_at(target_idx, auto_play, 0, 0u);
}

static uint32_t seek_step_ms(uint32_t jump_idx, int paused) {
    if (paused) {
        /* 120 ms scrub cadence while paused */
        if (jump_idx < 16u) return 1000u;
        if (jump_idx < 36u) return 5000u;
        if (jump_idx < 56u) return 15000u;
        return 30000u;
    }
    /* 420 ms live audible cue/review cadence while playing */
    if (jump_idx < 4u)  return 2000u;
    if (jump_idx < 10u) return 5000u;
    if (jump_idx < 18u) return 15000u;
    if (jump_idx < 26u) return 30000u;
    return 60000u;
}

static void speak_timestamp_ms(uint32_t ms) {
    uint32_t total_sec = ms / 1000u;
    uint32_t hrs = total_sec / 3600u;
    uint32_t mins = (total_sec % 3600u) / 60u;
    uint32_t secs = total_sec % 60u;
    if (hrs > 0u) {
        update_snprintf(g_msg_buf, sizeof(g_msg_buf), "%u hour%s %u minute%s %u",
                        (unsigned)hrs, (hrs == 1u) ? "" : "s",
                        (unsigned)mins, (mins == 1u) ? "" : "s",
                        (unsigned)secs);
    } else if (mins > 0u) {
        if (secs > 0u) {
            update_snprintf(g_msg_buf, sizeof(g_msg_buf), "%u minute%s %u",
                            (unsigned)mins, (mins == 1u) ? "" : "s",
                            (unsigned)secs);
        } else {
            update_snprintf(g_msg_buf, sizeof(g_msg_buf), "%u minute%s",
                            (unsigned)mins, (mins == 1u) ? "" : "s");
        }
    } else {
        update_snprintf(g_msg_buf, sizeof(g_msg_buf), "%u second%s",
                        (unsigned)secs, (secs == 1u) ? "" : "s");
    }
    fmode_tts_speak_ascii(g_msg_buf);
}

static void perform_seek_step(int dir, int is_paused) {
    uint32_t step = seek_step_ms(g_seek_jump_cnt, is_paused);
    g_seek_jump_cnt++;

    if (!is_paused && fmode_play_is_active()) {
        fmode_play_poll_tick();
    }

    uint32_t dur_ms = fmode_play_duration_ms();
    int64_t target = (int64_t)g_seek_pos_ms + (int64_t)dir * (int64_t)step;

    if (dir < 0 && target < 0) {
        int prev_idx = find_neighbor_audio_entry(g_browse_cursor, -1);
        if (prev_idx >= 0 &&
            fs_browser_build_entry_path_w(prev_idx, g_seek_probe_path_w, FMODE_MAX_PATH) == 0) {
            uint32_t prev_dur = fmode_play_probe_duration_ms(g_seek_probe_path_w);
            uint32_t min_tail = (prev_dur > 3000u) ? 3000u : prev_dur;
            uint32_t tail_off = (step > min_tail) ? step : min_tail;
            if (tail_off > prev_dur) {
                tail_off = (prev_dur > 2000u) ? 2000u :
                           (prev_dur > 500u)  ? 500u  : prev_dur;
            }
            uint32_t prev_pos = (prev_dur > tail_off) ? (prev_dur - tail_off) : 0u;
            g_seek_pos_ms = prev_pos;
            g_seek_hit_bound = 0;
            g_seek_jump_cnt = 0;
            switch_playback_track_at(prev_idx, 1, is_paused, prev_pos);
            return;
        }
        g_seek_pos_ms = 0u;
        if (!is_paused && fmode_play_is_active()) {
            fmode_play_seek_to_ms(0u);
        }
        if (!g_seek_hit_bound) {
            if (is_paused) fw_geal_beep(0x20);
            g_seek_hit_bound = 1;
        }
        render_screen();
        return;
    }

    if (dir > 0 && ((dur_ms > 0u && target >= (int64_t)dur_ms) || (!is_paused && !fmode_play_is_active()))) {
        int next_idx = find_neighbor_audio_entry(g_browse_cursor, 1);
        if (next_idx >= 0) {
            g_seek_pos_ms = 0u;
            g_seek_hit_bound = 0;
            g_seek_jump_cnt = 0;
            switch_playback_track_at(next_idx, 1, is_paused, 0u);
            return;
        }
        uint32_t end_clamp = is_paused ? dur_ms : ((dur_ms > 500u) ? (dur_ms - 500u) : 0u);
        g_seek_pos_ms = end_clamp;
        if (!is_paused && fmode_play_is_active()) {
            fmode_play_seek_to_ms(end_clamp);
        }
        if (!g_seek_hit_bound) {
            if (is_paused) fw_geal_beep(0x20);
            g_seek_hit_bound = 1;
        }
        render_screen();
        return;
    }

    if (target < 0) target = 0;
    g_seek_pos_ms = (uint32_t)target;
    g_seek_hit_bound = 0;
    if (!is_paused && fmode_play_is_active()) {
        fmode_play_seek_to_ms(g_seek_pos_ms);
    }
    render_screen();
}

static void handle_playback_seek_rep(int dir, int is_held) {
    if (g_state != FMODE_STATE_PLAYING && g_state != FMODE_STATE_PLAY_PAUSED) {
        clear_seek_state();
        return;
    }
    int is_paused = (g_state == FMODE_STATE_PLAY_PAUSED);

    if (!is_held) {
        if (g_seek_dir != 0) {
            uint32_t final_pos = g_seek_pos_ms;
            if (is_paused && fmode_play_is_active()) {
                fmode_play_seek_to_ms(final_pos);
            }
            clear_seek_state();
            if (!fmode_play_is_active()) {
                g_state = FMODE_STATE_PLAY_STOPPED;
            }
            render_screen();
            if (is_paused && g_state == FMODE_STATE_PLAY_PAUSED && fw_is_voice_guide_on()) {
                speak_timestamp_ms(final_pos);
            }
        }
        return;
    }

    if (g_seek_dir != dir) {
        g_seek_dir = dir;
        g_seek_tick_cnt = 0;
        g_seek_jump_cnt = 0;
        g_seek_hit_bound = 0;
        g_seek_pos_ms = (uint32_t)fmode_play_pos_ms();
        if (!is_paused) {
            fmode_play_set_seek_mode(1);
        } else {
            fw_geal_beep(4);
        }
        perform_seek_step(dir, is_paused);
        return;
    }

    g_seek_tick_cnt++;
    uint32_t stride = is_paused ? 2u : 7u; /* 120 ms paused scrub, 420 ms live cue/review */
    if ((g_seek_tick_cnt % stride) == 0u) {
        perform_seek_step(dir, is_paused);
    }
}

static void handle_playback_key(uint16_t key, int16_t *ev) {
    switch (key) {
    case DM5_KEY_F1:
        /* Native Recorder parity: F1 goes back to file list */
        clear_seek_state();
        fmode_play_flush_volume();
        if (fmode_play_is_active()) {
            fmode_play_stop();
        }
        fw_geal_beep(8);
        enter_browse_state(g_browse_cursor, 1);
        return;

    case DM5_KEY_UP:
    case DM5_KEY_UP_REP: {
        if (key == DM5_KEY_UP_REP && (*(int *)(ev + 2) != 1)) return;
        int vol = fmode_play_get_volume();
        int new_vol = (vol < 30) ? (vol + 1) : 30;
        if (new_vol != vol) {
            fmode_play_set_volume(new_vol);
        }
        render_screen();
        if (key == DM5_KEY_UP && g_state != FMODE_STATE_PLAYING) {
            fw_geal_beep((new_vol >= 30) ? 0x20 : 1);
        }
        return;
    }

    case DM5_KEY_DOWN:
    case DM5_KEY_DOWN_REP: {
        if (key == DM5_KEY_DOWN_REP && (*(int *)(ev + 2) != 1)) return;
        int vol = fmode_play_get_volume();
        int new_vol = (vol > 0) ? (vol - 1) : 0;
        if (new_vol != vol) {
            fmode_play_set_volume(new_vol);
        }
        render_screen();
        if (key == DM5_KEY_DOWN && g_state != FMODE_STATE_PLAYING) {
            fw_geal_beep((new_vol == 0) ? 0x20 : 8);
        }
        return;
    }

    case DM5_KEY_OK:
        clear_seek_state();
        if (g_state == FMODE_STATE_PLAY_STOPPED) {
            if (fmode_play_start(g_active_file_path_w) == 0) {
                g_state = FMODE_STATE_PLAYING;
                render_screen();
            } else {
                fw_geal_beep(0x800);
                fmode_tts_speak_ascii("Playback error");
            }
        } else {
            fmode_play_toggle_pause();
            g_state = fmode_play_is_paused() ? FMODE_STATE_PLAY_PAUSED : FMODE_STATE_PLAYING;
            render_screen();
            if (g_state == FMODE_STATE_PLAY_PAUSED) {
                fmode_tts_speak_ascii("Paused");
            }
        }
        return;

    case DM5_KEY_STOP:
        clear_seek_state();
        if (fmode_play_is_active()) {
            fmode_play_stop();
        }
        g_state = FMODE_STATE_PLAY_STOPPED;
        fw_geal_beep(8);
        render_screen();
        fmode_tts_speak_ascii("Stopped");
        return;

    case DM5_KEY_LEFT:
        clear_seek_state();
        /* CD-player style previous: restart current file if >= 2.0s in; otherwise previous audio file */
        if (fmode_play_is_active() && fmode_play_pos_ms() >= DM5_PREV_RESTART_THRESHOLD_MS) {
            fmode_play_restart();
            render_screen();
            return;
        }
        {
            int prev_idx = find_adjacent_audio_entry(g_browse_cursor, -1);
            if (prev_idx >= 0) {
                if (prev_idx == g_browse_cursor && fmode_play_is_active()) {
                    fmode_play_restart();
                    render_screen();
                } else {
                    switch_playback_track(prev_idx, g_state != FMODE_STATE_PLAY_STOPPED);
                }
            }
        }
        return;

    case DM5_KEY_RIGHT: {
        clear_seek_state();
        /* CD-player style next: skip to next audio file in current folder */
        int next_idx = find_adjacent_audio_entry(g_browse_cursor, 1);
        if (next_idx >= 0) {
            if (next_idx == g_browse_cursor && fmode_play_is_active()) {
                fmode_play_restart();
                render_screen();
            } else {
                switch_playback_track(next_idx, g_state != FMODE_STATE_PLAY_STOPPED);
            }
        }
        return;
    }

    case DM5_KEY_LEFT_REP:
        handle_playback_seek_rep(-1, *(int32_t *)(ev + 2) == 1);
        return;

    case DM5_KEY_RIGHT_REP:
        handle_playback_seek_rep(1, *(int32_t *)(ev + 2) == 1);
        return;

    case DM5_KEY_F2:
        if (g_state == FMODE_STATE_PLAY_STOPPED) {
            open_delete_confirm(g_browse_cursor);
        }
        return;

    case DM5_KEY_F3:
        clear_seek_state();
        fw_geal_beep(4);
        open_context_menu(1);
        return;

    default:
        /* System events fall through cleanly */
        fw_default_sys_event(ev);
        return;
    }
}

static void handle_recording_key(uint16_t key, int16_t *ev) {
    switch (key) {
    case DM5_KEY_REC:
        fmode_rec_toggle_pause();
        g_state = fmode_rec_is_paused() ? FMODE_STATE_REC_PAUSED : FMODE_STATE_RECORDING;
        render_screen();
        return;

    case DM5_KEY_STOP: {
        uint16_t saved_name[FMODE_MAX_NAME];
        saved_name[0] = 0;
        fmode_rec_stop(saved_name, FMODE_MAX_NAME);
        fs_browser_refresh();
        int idx = (saved_name[0] != 0) ? fs_browser_find_name(saved_name) : g_browse_cursor;
        if (idx < 0) idx = 0;
        enter_browse_state(idx, 0);
        fmode_tts_speak_ascii("Recording saved");
        return;
    }

    default:
        /* Block accidental navigation keys while recording; forward system events (USB/power/alarm) */
        if (key >= 0x30) {
            if (key == 0x3A) {
                fmode_force_stop_media();
            }
            fw_default_sys_event(ev);
        }
        return;
    }
}

/* ---- Stage 0x0E Callbacks ---- */
void fmode_stage_on_enter(void) {
    fw_geal_status_bar_init();
    fs_browser_init();
    enter_browse_state(0, 1);
    fw_geal_set_timer(1, 1000); /* 1 Hz timer for elapsed time / EOF / SD poll */
}

void fmode_stage_on_exit(void) {
    fw_geal_stop_timer(1);
    fw_geal_stop_timer(2);
    if (g_state == FMODE_STATE_TEXT_EDIT) {
        text_editor_close();
        g_state = FMODE_STATE_BROWSE;
    }
    if (fw_geal_stage_get_submode() == 4) {
        fw_popup_close();
        fw_geal_set_submode(1);
    }
    fmode_force_stop_media();
    fmode_play_flush_volume();
    fs_browser_save_config();
}

void fmode_stage_on_event(int16_t *ev) {
    if (!ev) return;

    /* If a stock system popup (submode 4, SYSCNT bit 0x400 set by FUN_30207ecc) is active,
     * route events through the stock popup lifecycle (mirroring FUN_301b7eba) so it cleanly
     * closes (FUN_3020723e), clears SYSCNT bit 0x400 (which otherwise blocks power-off & USB),
     * and restores normal Folder Mode submode 1.
     */
    if (fw_geal_stage_get_submode() == 4) {
        if (fw_popup_tick(ev) > 0) {
            fw_popup_on_event(ev);
            return;
        }
        fw_popup_close();
        fw_geal_set_submode(1);
        render_screen();
        return;
    }

    /* Timer 2: debounced Voice Guide speech after held-key repeat in text editor */
    if (ev[0] == 2 && ev[1] == 2) {
        if (g_state == FMODE_STATE_TEXT_EDIT) {
            text_editor_on_timer();
        } else {
            fw_geal_stop_timer(2);
        }
        return;
    }

    /* Periodic 1 Hz stage timer (ev[0]==2, ev[1]==1): refresh status bar + poll media/SD */
    if (ev[0] == 2 && ev[1] == 1) {
        if (fs_browser_drive_letter() == 'D' && !fs_is_sd_mounted()) {
            fmode_force_stop_media();
            text_editor_close();
            fs_browser_go_drive_picker();
            enter_browse_state(0, 0);
            fmode_tts_speak_ascii("SD card removed");
            return;
        }
        if (g_state == FMODE_STATE_PLAYING || g_state == FMODE_STATE_PLAY_PAUSED) {
            fmode_play_poll_tick();
            if (!fmode_play_is_active()) {
                if (g_seek_dir > 0) {
                    /* Natural EOF mid-FF: let next FF tick advance to next track or clamp */
                } else {
                    clear_seek_state();
                    g_state = FMODE_STATE_PLAY_STOPPED;
                    fmode_tts_speak_ascii("Finished");
                }
            }
            if (g_seek_dir == 0) {
                render_screen();
            }
        } else if (g_state == FMODE_STATE_RECORDING || g_state == FMODE_STATE_REC_PAUSED) {
            fmode_rec_poll_tick();
            render_screen();
        }
        fw_default_sys_event(ev);
        return;
    }

    /* Check SD card removal event (0x39 / 0x3B with payload 0) */
    if (ev[0] == DM5_EV_KEY && (ev[1] == DM5_EV_SD_CHANGED_1 || ev[1] == DM5_EV_SD_CHANGED_2)) {
        if (fs_browser_drive_letter() == 'D' && !fs_is_sd_mounted()) {
            fmode_force_stop_media();
            text_editor_close();
            fs_browser_go_drive_picker();
            enter_browse_state(0, 0);
            fmode_tts_speak_ascii("SD card removed");
            return;
        }
        if (fs_browser_depth() == 0) {
            fs_browser_refresh();
            enter_browse_state(0, 0);
        }
        return;
    }

    /* Non-key event (other timers, repaint ticks, etc.): forward cleanly without stopping media!
     * Stage exit transitions (USB attach, power off, alarm) invoke fmode_stage_on_exit() which
     * cleanly flushes playback/recording.
     */
    if (ev[0] != DM5_EV_KEY) {
        fw_default_sys_event(ev);
        return;
    }

    uint16_t key = (uint16_t)ev[1];
    switch (g_state) {
    case FMODE_STATE_BROWSE:         handle_browse_key(key, ev); break;
    case FMODE_STATE_CONTEXT_MENU:   handle_context_menu_key(key, ev); break;
    case FMODE_STATE_CONFIRM_DELETE: handle_confirm_delete_key(key, ev); break;
    case FMODE_STATE_PLAYING:
    case FMODE_STATE_PLAY_PAUSED:
    case FMODE_STATE_PLAY_STOPPED:   handle_playback_key(key, ev); break;
    case FMODE_STATE_RECORDING:
    case FMODE_STATE_REC_PAUSED:     handle_recording_key(key, ev); break;
    case FMODE_STATE_TEXT_EDIT:      text_editor_handle_key(key, ev); break;
    }
}

int fmode_stage_on_stage_msg(int msg, int a1, int a2, int a3) {
    (void)a1; (void)a2; (void)a3;
    if (msg == 1) {
        /* Periodic 1 Hz stage timer */
        if (fs_browser_drive_letter() == 'D' && !fs_is_sd_mounted()) {
            fmode_force_stop_media();
            fs_browser_go_drive_picker();
            enter_browse_state(0, 0);
            fmode_tts_speak_ascii("SD card removed");
            return 0;
        }
        if (g_state == FMODE_STATE_PLAYING || g_state == FMODE_STATE_PLAY_PAUSED) {
            fmode_play_poll_tick();
            if (!fmode_play_is_active()) {
                if (g_seek_dir > 0) {
                    /* Natural EOF mid-FF: let next FF tick advance to next track or clamp */
                } else {
                    clear_seek_state();
                    g_state = FMODE_STATE_PLAY_STOPPED;
                    fmode_tts_speak_ascii("Finished");
                }
            }
            if (g_seek_dir == 0) {
                render_screen();
            }
        } else if (g_state == FMODE_STATE_RECORDING || g_state == FMODE_STATE_REC_PAUSED) {
            fmode_rec_poll_tick();
            render_screen();
        }
    }
    return 0;
}

/* ---- Stage 0x0E Callback Wrappers installed at 0x30c9cef8 ---- */
__attribute__((used))
void hook_pic_on_enter(void) {
    if (g_folder_mode_active) {
        fmode_stage_on_enter();
    } else {
        fw_pic_on_enter();
    }
}

__attribute__((used))
void hook_pic_on_exit(void) {
    if (g_folder_mode_active) {
        fmode_stage_on_exit();
    } else {
        fw_pic_on_exit();
    }
}

__attribute__((used))
void hook_pic_on_event(int16_t *ev) {
    if (g_folder_mode_active) {
        fmode_stage_on_event(ev);
    } else {
        fw_pic_on_event(ev);
    }
}

__attribute__((used))
int hook_pic_on_stage_msg(int msg, int a1, int a2, int a3) {
    if (g_folder_mode_active) {
        return fmode_stage_on_stage_msg(msg, a1, a2, a3);
    }
    return fw_pic_on_stage_msg(msg, a1, a2, a3);
}
