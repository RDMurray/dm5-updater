#include "folder_mode.h"

/* Static buffers in overlay .bss (never allocate large FAT structs on UART/USRAPP stacks!) */
static ShellNode   g_fmode_shell_node;
static int         g_fmode_shell_registered = 0;
static FatFindCtxW g_shell_find_ctx;
static uint16_t    g_shell_path_w[260];
static char        g_shell_line[256];
static char        g_shell_dir_ascii[260];

/* Stock shell init globals from FUN_30008688 (literals at 0x300089a0 & 0x300089a4) */
static void run_stock_shell_init(void) {
    uint16_t *flag_base = *(uint16_t **)0x300089a0;
    uint32_t  master_fn = *(uint32_t *)0x300089a4;
    if (*flag_base == 0) {
        ShellNode *stock_node = (ShellNode *)(flag_base + 2);
        stock_node->handler = (int (*)(int, char **))master_fn;
        fw_shell_add_node(stock_node);
        *flag_base = 1;
    }
}

static void cmd_status(void) {
    uint32_t vol_mask = *DM5_MOUNT_VOL_MASK_ADDR;
    int sd_det = fw_sd_card_detect();
    int simple = fw_is_simple_mode();
    int vg = fw_is_voice_guide_on();
    dm5_utf16_to_ascii(g_shell_dir_ascii, sizeof(g_shell_dir_ascii), fs_browser_cur_dir_w());
    update_snprintf(
        g_shell_line, sizeof(g_shell_line),
        "fmode: home=%d hcur=%d active=%d state=%d depth=%d count=%d dir=%s simple=%d vg=%d pvol=%d sd_det=%d vol=0x%x",
        g_on_home_screen,
        g_on_home_screen ? fw_geal_list_get_cursor(DM5_HOME_LIST_WIDGET) : -1,
        g_folder_mode_active,
        (int)fmode_get_state(),
        fs_browser_depth(),
        fs_browser_count(),
        g_shell_dir_ascii[0] ? g_shell_dir_ascii : "<ROOT>",
        simple, vg, fmode_play_get_volume(), sd_det, (unsigned)vol_mask);
    dm5_log_line(g_shell_line);
}

static void cmd_ls(const char *path_arg) {
    char pat_ascii[260];
    size_t len = dm5_strlen(path_arg);
    if (len == 0 || len > 240) {
        dm5_log_line("fmode ls: invalid path");
        return;
    }
    dm5_memcpy(pat_ascii, path_arg, len + 1);
    if (pat_ascii[len - 1] != '/' && pat_ascii[len - 1] != '\\') {
        pat_ascii[len++] = '/';
    }
    pat_ascii[len++] = '*';
    pat_ascii[len] = '\0';

    dm5_ascii_to_utf16(g_shell_path_w, 260, pat_ascii);
    dm5_memset(&g_shell_find_ctx, 0, sizeof(g_shell_find_ctx));

    int rc = fat_find_first_w(g_shell_path_w, 0x37, &g_shell_find_ctx);
    if (rc != 0) {
        update_snprintf(g_shell_line, sizeof(g_shell_line), "fmode ls: empty or error (%d) for %s", rc, path_arg);
        dm5_log_line(g_shell_line);
        return;
    }

    int count = 0;
    do {
        char name_ascii[128];
        if (g_shell_find_ctx.lfn_w[0] != 0) {
            dm5_utf16_to_ascii(name_ascii, sizeof(name_ascii), g_shell_find_ctx.lfn_w);
        } else {
            dm5_memcpy(name_ascii, g_shell_find_ctx.short_name, 13);
            name_ascii[12] = '\0';
        }
        int is_dir = (g_shell_find_ctx.attr & FAT_ATTR_DIR) != 0;
        update_snprintf(
            g_shell_line, sizeof(g_shell_line),
            "  %s %10u  %s",
            is_dir ? "<DIR>" : "FILE ",
            (unsigned)g_shell_find_ctx.size,
            name_ascii);
        dm5_log_line(g_shell_line);
        count++;
        rc = fat_find_next_w(&g_shell_find_ctx);
    } while (rc == 0 && count < 200);

    fat_find_close_w(&g_shell_find_ctx);
    update_snprintf(g_shell_line, sizeof(g_shell_line), "fmode ls: %d entries", count);
    dm5_log_line(g_shell_line);
}

static void cmd_mkdir(const char *path_arg) {
    dm5_ascii_to_utf16(g_shell_path_w, 260, path_arg);
    dm5_path_slashes_to_backslashes(g_shell_path_w);
    int rc = fat_mkdir_w(g_shell_path_w);
    update_snprintf(g_shell_line, sizeof(g_shell_line), "fmode mkdir %s -> %d", path_arg, rc);
    dm5_log_line(g_shell_line);
}

static void cmd_rm(const char *path_arg) {
    dm5_ascii_to_utf16(g_shell_path_w, 260, path_arg);
    dm5_path_slashes_to_backslashes(g_shell_path_w);
    int rc = fat_rmdir_w(g_shell_path_w);
    if (rc != 0) {
        rc = fat_unlink_w(g_shell_path_w);
    }
    update_snprintf(g_shell_line, sizeof(g_shell_line), "fmode rm %s -> %d", path_arg, rc);
    dm5_log_line(g_shell_line);
}

static void cmd_speak(int argc, char **argv) {
    char msg[160];
    size_t pos = 0;
    for (int i = 2; i < argc && pos + 2 < sizeof(msg); i++) {
        if (i > 2) msg[pos++] = ' ';
        const char *w = argv[i];
        while (*w && pos + 1 < sizeof(msg)) {
            msg[pos++] = *w++;
        }
    }
    msg[pos] = '\0';
    size_t ulen = dm5_ascii_to_utf16(g_shell_path_w, 260, msg);
    fmode_tts_mark_enqueue();
    int rc = TTS_SpeakUTF16(g_shell_path_w, (int)ulen);
    update_snprintf(g_shell_line, sizeof(g_shell_line), "fmode speak (%u chars) -> %d", (unsigned)ulen, rc);
    dm5_log_line(g_shell_line);
}

static void cmd_list_ui(void) {
    int n = fs_browser_count();
    int cur = fw_geal_list_get_cursor(DM5_PICT_LIST_WIDGET);
    update_snprintf(g_shell_line, sizeof(g_shell_line), "fmode ui: count=%d cursor=%d", n, cur);
    dm5_log_line(g_shell_line);
    for (int i = 0; i < n && i < 32; i++) {
        const FolderEntry *e = fs_browser_entry(i);
        dm5_utf16_to_ascii(g_shell_dir_ascii, sizeof(g_shell_dir_ascii), e->name_w);
        update_snprintf(g_shell_line, sizeof(g_shell_line), "  [%d]%s %s (%s)",
                        i, (i == cur) ? "*" : " ", g_shell_dir_ascii, e->is_dir ? "DIR" : "AUDIO");
        dm5_log_line(g_shell_line);
    }
}

static int fmode_shell_handler(int argc, char **argv) {
    if (argc < 1 || dm5_strcmp(argv[0], "fmode") != 0) {
        return 0;
    }
    if (argc < 2 || dm5_strcmp(argv[1], "status") == 0) {
        cmd_status();
        return 1;
    }
    if (dm5_strcmp(argv[1], "ui") == 0) {
        cmd_list_ui();
        return 1;
    }
    if (dm5_strcmp(argv[1], "ls") == 0 && argc >= 3) {
        cmd_ls(argv[2]);
        return 1;
    }
    if (dm5_strcmp(argv[1], "mkdir") == 0 && argc >= 3) {
        cmd_mkdir(argv[2]);
        return 1;
    }
    if (dm5_strcmp(argv[1], "rm") == 0 && argc >= 3) {
        cmd_rm(argv[2]);
        return 1;
    }
    if (dm5_strcmp(argv[1], "speak") == 0 && argc >= 3) {
        cmd_speak(argc, argv);
        return 1;
    }
    if (dm5_strcmp(argv[1], "play") == 0 && argc >= 3) {
        dm5_ascii_to_utf16(g_shell_path_w, 260, argv[2]);
        int rc = fmode_play_start(g_shell_path_w);
        update_snprintf(g_shell_line, sizeof(g_shell_line), "fmode play %s -> %d", argv[2], rc);
        dm5_log_line(g_shell_line);
        return 1;
    }
    if (dm5_strcmp(argv[1], "ttsstats") == 0) {
        fmode_tts_format_stats(g_shell_line, sizeof(g_shell_line));
        dm5_log_line(g_shell_line);
        return 1;
    }
    if (dm5_strcmp(argv[1], "ttsspeed") == 0 && argc >= 3) {
        uint32_t v = 0;
        for (const char *p = argv[2]; *p >= '0' && *p <= '9'; p++) {
            v = v * 10u + (uint32_t)(*p - '0');
        }
        fmode_tts_set_speed_override(v);
        update_snprintf(g_shell_line, sizeof(g_shell_line), "ttsspeed override=%u", (unsigned)v);
        dm5_log_line(g_shell_line);
        return 1;
    }
    if (dm5_strcmp(argv[1], "clockstate") == 0) {
        fmode_clock_format_state(g_shell_line, sizeof(g_shell_line));
        dm5_log_line(g_shell_line);
        return 1;
    }
    if (dm5_strcmp(argv[1], "editstate") == 0) {
        text_editor_format_state(g_shell_line, sizeof(g_shell_line));
        dm5_log_line(g_shell_line);
        return 1;
    }
    if (dm5_strcmp(argv[1], "prefplay") == 0) {
        fmode_pref_play_format_state(g_shell_line, sizeof(g_shell_line));
        dm5_log_line(g_shell_line);
        return 1;
    }
    if (dm5_strcmp(argv[1], "mp3dec") == 0) {
        if (argc >= 3) {
            if (dm5_strcasecmp(argv[2], "rockbox") == 0) {
                fmode_cfg_set_mp3_decoder(MP3_DEC_ROCKBOX);
            } else if (dm5_strcasecmp(argv[2], "dsp") == 0) {
                fmode_cfg_set_mp3_decoder(MP3_DEC_DSP);
            }
        }
        update_snprintf(g_shell_line, sizeof(g_shell_line), "mp3dec=%s",
                        (fmode_cfg_get_mp3_decoder() == MP3_DEC_ROCKBOX) ? "rockbox" : "dsp");
        dm5_log_line(g_shell_line);
        return 1;
    }
    if (dm5_strcmp(argv[1], "playinfo") == 0) {
        fmode_play_format_info(g_shell_line, sizeof(g_shell_line));
        dm5_log_line(g_shell_line);
        return 1;
    }
    if (dm5_strcmp(argv[1], "stop") == 0) {
        fmode_force_stop_media();
        dm5_log_line("fmode stop -> 0");
        return 1;
    }
    dm5_log_line("usage: fmode status | ui | ls <p> | mkdir <p> | rm <p> | speak <t> | play <p> | stop");
    return 1;
}

/* Hook entry replacing FUN_30008688 (called once at UART0 shell startup). */
__attribute__((used))
void hook_shell_init(void) {
    run_stock_shell_init();
    if (!g_fmode_shell_registered) {
        g_fmode_shell_node.next = 0;
        g_fmode_shell_node.handler = fmode_shell_handler;
        fw_shell_add_node(&g_fmode_shell_node);
        g_fmode_shell_registered = 1;
    }
}
