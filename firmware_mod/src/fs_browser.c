#include "folder_mode.h"

/* All large buffers live in overlay .bss (0x33600000+), NEVER on USRAPP's 4 KiB stack! */
static FatFindCtxW g_find_ctx;
static FolderEntry g_entries[FMODE_MAX_ENTRIES];
static int         g_entry_count = 0;

static uint16_t    g_cur_dir_w[FMODE_MAX_PATH];   /* e.g. L"D:/Notes/Sub" or L"" at drive picker */
static char        g_cur_dir_83[FMODE_MAX_PATH];  /* Parallel 8.3 ASCII path for AudEnc */
static int         g_depth = 0;                   /* 0 = drive picker, 1 = C:/ or D:/, 2+ = subdirs */
static char        g_drive_letter = 0;            /* 'C' or 'D' when depth >= 1 */
static int         g_cursor_stack[FMODE_MAX_DEPTH];

static uint16_t    g_tmp_path_w[FMODE_MAX_PATH];
static uint8_t     g_stat_buf[128];

/* Isolated config file on C:/System/dm5mod.cfg (never touches stock T2020_def_prm.dat) */
#define DM5MOD_CFG_MAGIC   0x4D354D44u /* "DM5M" */
#define DM5MOD_CFG_VERSION 2u

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t checksum;
    uint16_t last_dir_w[FMODE_MAX_PATH];
} Dm5ModConfigV1;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t checksum;
    uint16_t last_dir_w[FMODE_MAX_PATH];
    uint8_t  mp3_decoder; /* Mp3DecoderPref: 0=DSP, 1=Rockbox */
    uint8_t  reserved[15];
} Dm5ModConfig;

static Dm5ModConfig   g_cfg_buf;
static int            g_cfg_loaded = 0;
static Mp3DecoderPref g_mp3_decoder_pref = MP3_DEC_DSP;

int fs_is_sd_mounted(void) {
    uint32_t mask = *DM5_MOUNT_VOL_MASK_ADDR;
    return (fw_sd_card_detect() == 1) && ((mask & DM5_VOL_BIT_SD) != 0);
}

int fs_is_emmc_mounted(void) {
    uint32_t mask = *DM5_MOUNT_VOL_MASK_ADDR;
    return (mask & DM5_VOL_BIT_EMMC) != 0;
}

static int is_safe_user_path_w(const uint16_t *path_w) {
    if (!path_w) return 0;
    uint16_t d = path_w[0];
    if (d != 'C' && d != 'c' && d != 'D' && d != 'd') return 0;
    if (path_w[1] != ':') return 0;
    /* Block A:/B: and any .. traversal */
    for (size_t i = 0; path_w[i]; i++) {
        if (path_w[i] == '.' && path_w[i + 1] == '.') return 0;
    }
    return 1;
}

static int is_protected_name_w(const uint16_t *name_w, int depth) {
    if (!name_w || name_w[0] == 0) return 1;
    if (name_w[0] == '.' && (name_w[1] == 0 || (name_w[1] == '.' && name_w[2] == 0))) {
        return 1;
    }
    if (depth == 1) {
        static const uint16_t sys_w[] = { 'S','y','s','t','e','m', 0 };
        if (dm5_utf16_casecmp(name_w, sys_w) == 0) return 1;
    }
    return 0;
}

AudioFmt fs_detect_audio_fmt(const uint16_t *name_w) {
    if (!name_w) return AUDIO_FMT_NONE;
    size_t len = dm5_utf16_len(name_w);
    if (len < 4) return AUDIO_FMT_NONE;

    size_t dot = len;
    for (size_t i = len; i > 0; i--) {
        if (name_w[i - 1] == '.') {
            dot = i - 1;
            break;
        }
    }
    if (dot == 0 || dot == len || (len - dot - 1) < 2 || (len - dot - 1) > 5) {
        return AUDIO_FMT_NONE;
    }

    char ext[8];
    size_t elen = len - dot - 1;
    for (size_t i = 0; i < elen; i++) {
        uint16_t c = name_w[dot + 1 + i];
        ext[i] = (c < 128) ? (char)c : '?';
    }
    ext[elen] = '\0';

    if (dm5_strcasecmp(ext, "wav") == 0)  return AUDIO_FMT_WAV;
    if (dm5_strcasecmp(ext, "mp3") == 0)  return AUDIO_FMT_MP3;
    if (dm5_strcasecmp(ext, "wma") == 0)  return AUDIO_FMT_WMA;
    if (dm5_strcasecmp(ext, "flac") == 0) return AUDIO_FMT_FLAC;
    if (dm5_strcasecmp(ext, "fla") == 0)  return AUDIO_FMT_FLAC;
    if (dm5_strcasecmp(ext, "ogg") == 0)  return AUDIO_FMT_OGG;
    if (dm5_strcasecmp(ext, "oga") == 0)  return AUDIO_FMT_OGG;
    if (dm5_strcasecmp(ext, "opus") == 0) return AUDIO_FMT_OPUS;
    if (dm5_strcasecmp(ext, "m4a") == 0)  return AUDIO_FMT_M4A;
    if (dm5_strcasecmp(ext, "mp4") == 0)  return AUDIO_FMT_M4A;
    if (dm5_strcasecmp(ext, "aac") == 0)  return AUDIO_FMT_M4A;
    if (dm5_strcasecmp(ext, "aif") == 0)  return AUDIO_FMT_AIFF;
    if (dm5_strcasecmp(ext, "aiff") == 0) return AUDIO_FMT_AIFF;
    if (dm5_strcasecmp(ext, "wv") == 0)   return AUDIO_FMT_WV;
    return AUDIO_FMT_NONE;
}

static uint32_t cfg_checksum_v1(const Dm5ModConfigV1 *cfg) {
    uint32_t sum = cfg->magic ^ cfg->version;
    for (size_t i = 0; i < FMODE_MAX_PATH; i++) {
        sum = (sum * 33u) + cfg->last_dir_w[i];
    }
    return sum;
}

static uint32_t cfg_checksum_v2(const Dm5ModConfig *cfg) {
    uint32_t sum = cfg->magic ^ cfg->version;
    for (size_t i = 0; i < FMODE_MAX_PATH; i++) {
        sum = (sum * 33u) + cfg->last_dir_w[i];
    }
    sum = (sum * 33u) + (uint32_t)cfg->mp3_decoder;
    for (size_t i = 0; i < sizeof(cfg->reserved); i++) {
        sum = (sum * 33u) + (uint32_t)cfg->reserved[i];
    }
    return sum;
}

void fmode_cfg_load(void) {
    if (g_cfg_loaded) return;
    g_cfg_loaded = 1;
    dm5_memset(&g_cfg_buf, 0, sizeof(g_cfg_buf));
    g_mp3_decoder_pref = MP3_DEC_DSP;

    dm5_ascii_to_utf16(g_tmp_path_w, FMODE_MAX_PATH, "C:\\System\\dm5mod.cfg");
    static const uint16_t mode_rb[] = { 'r', 'b', 0 };
    void *fp = firmware_wfopen(g_tmp_path_w, mode_rb);
    if (!fp) return;

    size_t n = firmware_fread(&g_cfg_buf, 1, sizeof(g_cfg_buf), fp);
    firmware_fclose(fp);

    if (n == sizeof(Dm5ModConfig) &&
        g_cfg_buf.magic == DM5MOD_CFG_MAGIC &&
        g_cfg_buf.version == DM5MOD_CFG_VERSION &&
        g_cfg_buf.checksum == cfg_checksum_v2(&g_cfg_buf)) {
        g_mp3_decoder_pref = (g_cfg_buf.mp3_decoder == MP3_DEC_ROCKBOX)
                                 ? MP3_DEC_ROCKBOX
                                 : MP3_DEC_DSP;
        return;
    }

    if (n >= sizeof(Dm5ModConfigV1) &&
        g_cfg_buf.magic == DM5MOD_CFG_MAGIC &&
        g_cfg_buf.version == 1u) {
        Dm5ModConfigV1 v1;
        dm5_memcpy(&v1, &g_cfg_buf, sizeof(v1));
        if (v1.checksum == cfg_checksum_v1(&v1)) {
            g_cfg_buf.version = DM5MOD_CFG_VERSION;
            g_cfg_buf.mp3_decoder = (uint8_t)MP3_DEC_DSP;
            dm5_memset(g_cfg_buf.reserved, 0, sizeof(g_cfg_buf.reserved));
            g_cfg_buf.checksum = cfg_checksum_v2(&g_cfg_buf);
            return;
        }
    }

    dm5_memset(&g_cfg_buf, 0, sizeof(g_cfg_buf));
}

void fmode_cfg_save(void) {
    g_cfg_buf.magic = DM5MOD_CFG_MAGIC;
    g_cfg_buf.version = DM5MOD_CFG_VERSION;
    if (g_depth > 0 && is_safe_user_path_w(g_cur_dir_w)) {
        dm5_utf16_copy(g_cfg_buf.last_dir_w, FMODE_MAX_PATH, g_cur_dir_w);
    }
    g_cfg_buf.mp3_decoder = (uint8_t)g_mp3_decoder_pref;
    dm5_memset(g_cfg_buf.reserved, 0, sizeof(g_cfg_buf.reserved));
    g_cfg_buf.checksum = cfg_checksum_v2(&g_cfg_buf);

    dm5_ascii_to_utf16(g_tmp_path_w, FMODE_MAX_PATH, "C:\\System\\dm5mod.cfg");
    static const uint16_t mode_wb[] = { 'w', 'b', 0 };
    void *fp = firmware_wfopen(g_tmp_path_w, mode_wb);
    if (fp) {
        firmware_fwrite(&g_cfg_buf, 1, sizeof(g_cfg_buf), fp);
        firmware_fclose(fp);
    }
}

Mp3DecoderPref fmode_cfg_get_mp3_decoder(void) {
    fmode_cfg_load();
    return g_mp3_decoder_pref;
}

void fmode_cfg_set_mp3_decoder(Mp3DecoderPref pref) {
    fmode_cfg_load();
    g_mp3_decoder_pref = (pref == MP3_DEC_ROCKBOX) ? MP3_DEC_ROCKBOX : MP3_DEC_DSP;
    fmode_cfg_save();
}

static void populate_drive_picker(void) {
    g_entry_count = 0;
    g_depth = 0;
    g_drive_letter = 0;
    g_cur_dir_w[0] = 0;
    g_cur_dir_83[0] = '\0';

    if (fs_is_emmc_mounted()) {
        FolderEntry *e = &g_entries[g_entry_count++];
        dm5_memset(e, 0, sizeof(*e));
        dm5_ascii_to_utf16(e->name_w, FMODE_MAX_NAME, "Internal (C:)");
        dm5_memcpy(e->short_name, "C:", 3);
        e->is_dir = 1;
        e->is_drive = 1;
        e->drive_letter = 'C';
    }
    if (fs_is_sd_mounted()) {
        FolderEntry *e = &g_entries[g_entry_count++];
        dm5_memset(e, 0, sizeof(*e));
        dm5_ascii_to_utf16(e->name_w, FMODE_MAX_NAME, "SD Card (D:)");
        dm5_memcpy(e->short_name, "D:", 3);
        e->is_dir = 1;
        e->is_drive = 1;
        e->drive_letter = 'D';
    }
}

static int compare_entries(const FolderEntry *a, const FolderEntry *b) {
    if (a->is_dir != b->is_dir) {
        return a->is_dir ? -1 : 1; /* Folders first */
    }
    return dm5_utf16_casecmp(a->name_w, b->name_w);
}

static void sort_entries(void) {
    /* Insertion sort: simple, fast on <= 512 entries, zero extra stack/heap */
    for (int i = 1; i < g_entry_count; i++) {
        FolderEntry key = g_entries[i];
        int j = i - 1;
        while (j >= 0 && compare_entries(&g_entries[j], &key) > 0) {
            g_entries[j + 1] = g_entries[j];
            j--;
        }
        g_entries[j + 1] = key;
    }
}

int fs_browser_refresh(void) {
    if (g_depth == 0) {
        populate_drive_picker();
        return g_entry_count;
    }
    if (g_drive_letter == 'D' && !fs_is_sd_mounted()) {
        populate_drive_picker();
        return g_entry_count;
    }
    if (!is_safe_user_path_w(g_cur_dir_w)) {
        populate_drive_picker();
        return g_entry_count;
    }

    g_entry_count = 0;
    dm5_utf16_copy(g_tmp_path_w, FMODE_MAX_PATH, g_cur_dir_w);
    size_t len = dm5_utf16_len(g_tmp_path_w);
    if (len > 0 && g_tmp_path_w[len - 1] != '/' && g_tmp_path_w[len - 1] != '\\') {
        dm5_utf16_append_ascii(g_tmp_path_w, FMODE_MAX_PATH, "/");
    }
    dm5_utf16_append_ascii(g_tmp_path_w, FMODE_MAX_PATH, "*");

    dm5_memset(&g_find_ctx, 0, sizeof(g_find_ctx));
    int rc = fat_find_first_w(g_tmp_path_w, 0x37, &g_find_ctx);
    if (rc != 0) {
        return 0;
    }

    do {
        uint8_t attr = g_find_ctx.attr;
        int is_dir = (attr & FAT_ATTR_DIR) != 0;
        int skip = 0;

        if (attr & (FAT_ATTR_HIDDEN | FAT_ATTR_SYSTEM | FAT_ATTR_VOLUME)) {
            skip = 1;
        }

        const uint16_t *src_name = (g_find_ctx.lfn_w[0] != 0) ? g_find_ctx.lfn_w : g_find_ctx.short_name_w;
        if (!skip && is_protected_name_w(src_name, g_depth)) {
            skip = 1;
        }

        AudioFmt afmt = AUDIO_FMT_NONE;
        if (!skip && !is_dir) {
            afmt = fs_detect_audio_fmt(src_name);
            if (afmt == AUDIO_FMT_NONE) {
                skip = 1;
            }
        }

        if (!skip && g_entry_count < FMODE_MAX_ENTRIES) {
            FolderEntry *e = &g_entries[g_entry_count++];
            dm5_memset(e, 0, sizeof(*e));
            dm5_utf16_copy(e->name_w, FMODE_MAX_NAME, src_name);
            dm5_memcpy(e->short_name, g_find_ctx.short_name, 13);
            e->short_name[12] = '\0';
            e->size = g_find_ctx.size;
            e->is_dir = (uint8_t)is_dir;
            e->audio_fmt = (uint8_t)afmt;
        }
        rc = fat_find_next_w(&g_find_ctx);
    } while (rc == 0);

    fat_find_close_w(&g_find_ctx);
    sort_entries();
    return g_entry_count;
}

void fs_browser_init(void) {
    /* Load persistent config (last_dir_w + mp3_decoder) from C:\System\dm5mod.cfg */
    fmode_cfg_load();
    if (g_cfg_buf.magic == DM5MOD_CFG_MAGIC &&
        g_cfg_buf.version == DM5MOD_CFG_VERSION &&
        is_safe_user_path_w(g_cfg_buf.last_dir_w)) {
        char drv = (char)g_cfg_buf.last_dir_w[0];
        if (drv >= 'a' && drv <= 'z') drv = (char)(drv - 'a' + 'A');
        if ((drv == 'C' && fs_is_emmc_mounted()) || (drv == 'D' && fs_is_sd_mounted())) {
            /* Verify directory still exists (for non-root paths) */
            dm5_utf16_copy(g_tmp_path_w, FMODE_MAX_PATH, g_cfg_buf.last_dir_w);
            dm5_path_slashes_to_backslashes(g_tmp_path_w);
            size_t l = dm5_utf16_len(g_tmp_path_w);
            int ok = (l <= 3) || (fat_stat_w(g_tmp_path_w, g_stat_buf) == 0);
            if (ok) {
                dm5_utf16_copy(g_cur_dir_w, FMODE_MAX_PATH, g_cfg_buf.last_dir_w);
                dm5_utf16_to_ascii(g_cur_dir_83, FMODE_MAX_PATH, g_cur_dir_w);
                g_drive_letter = drv;
                /* Compute depth from slash count */
                g_depth = 1;
                for (size_t i = 3; g_cur_dir_w[i]; i++) {
                    if (g_cur_dir_w[i] == '/' || g_cur_dir_w[i] == '\\') g_depth++;
                }
                if (g_depth >= FMODE_MAX_DEPTH) g_depth = FMODE_MAX_DEPTH - 1;
                fs_browser_refresh();
                return;
            }
        }
    }
    populate_drive_picker();
}

void fs_browser_save_config(void) {
    fmode_cfg_save();
}

int fs_browser_depth(void) { return g_depth; }
char fs_browser_drive_letter(void) { return g_drive_letter; }
const uint16_t *fs_browser_cur_dir_w(void) { return g_cur_dir_w; }
const char *fs_browser_cur_dir_83(void) { return g_cur_dir_83; }
int fs_browser_count(void) { return g_entry_count; }

const FolderEntry *fs_browser_entry(int idx) {
    if (idx < 0 || idx >= g_entry_count) return NULL;
    return &g_entries[idx];
}

int fs_browser_enter_index(int idx) {
    if (idx < 0 || idx >= g_entry_count) return -1;
    const FolderEntry *e = &g_entries[idx];
    if (!e->is_dir) return -1;
    if (g_depth >= FMODE_MAX_DEPTH - 1) return -1;

    g_cursor_stack[g_depth] = idx;

    if (e->is_drive) {
        g_drive_letter = (char)e->drive_letter;
        g_depth = 1;
        g_cur_dir_w[0] = (uint16_t)e->drive_letter;
        g_cur_dir_w[1] = ':';
        g_cur_dir_w[2] = 0;
        g_cur_dir_83[0] = (char)e->drive_letter;
        g_cur_dir_83[1] = ':';
        g_cur_dir_83[2] = '\0';
    } else {
        size_t len = dm5_utf16_len(g_cur_dir_w);
        size_t nlen = dm5_utf16_len(e->name_w);
        if (len + 1 + nlen >= FMODE_MAX_PATH - 4) return -1;
        dm5_utf16_append_ascii(g_cur_dir_w, FMODE_MAX_PATH, "/");
        dm5_utf16_append(g_cur_dir_w, FMODE_MAX_PATH, e->name_w);

        size_t l83 = dm5_strlen(g_cur_dir_83);
        size_t s83 = dm5_strlen(e->short_name);
        if (l83 + 1 + s83 < FMODE_MAX_PATH - 4) {
            g_cur_dir_83[l83++] = '/';
            dm5_memcpy(g_cur_dir_83 + l83, e->short_name, s83 + 1);
        }
        g_depth++;
    }

    fs_browser_refresh();
    return 0;
}

int fs_browser_go_up(int *out_prev_cursor) {
    if (g_depth <= 0) {
        return -1; /* Already at drive picker -> caller should exit to Main Menu */
    }
    g_depth--;
    int prev = g_cursor_stack[g_depth];

    if (g_depth == 0) {
        populate_drive_picker();
    } else {
        /* Strip last "/component" from both g_cur_dir_w and g_cur_dir_83 */
        size_t len = dm5_utf16_len(g_cur_dir_w);
        while (len > 2 && g_cur_dir_w[len - 1] != '/' && g_cur_dir_w[len - 1] != '\\') {
            len--;
        }
        if (len > 2) len--;
        g_cur_dir_w[len] = 0;

        size_t l83 = dm5_strlen(g_cur_dir_83);
        while (l83 > 2 && g_cur_dir_83[l83 - 1] != '/' && g_cur_dir_83[l83 - 1] != '\\') {
            l83--;
        }
        if (l83 > 2) l83--;
        g_cur_dir_83[l83] = '\0';

        fs_browser_refresh();
    }

    if (prev >= g_entry_count) prev = (g_entry_count > 0) ? (g_entry_count - 1) : 0;
    if (out_prev_cursor) *out_prev_cursor = prev;
    return 0;
}

void fs_browser_go_drive_picker(void) {
    populate_drive_picker();
}

int fs_browser_build_entry_path_w(int idx, uint16_t *out_w, size_t max_chars) {
    if (g_depth == 0 || idx < 0 || idx >= g_entry_count) return -1;
    dm5_utf16_copy(out_w, max_chars, g_cur_dir_w);
    dm5_utf16_append_ascii(out_w, max_chars, "/");
    dm5_utf16_append(out_w, max_chars, g_entries[idx].name_w);
    return is_safe_user_path_w(out_w) ? 0 : -1;
}

int fs_browser_find_name(const uint16_t *name_w) {
    for (int i = 0; i < g_entry_count; i++) {
        if (dm5_utf16_casecmp(g_entries[i].name_w, name_w) == 0) {
            return i;
        }
    }
    return -1;
}

static int is_fat_invalid_char(uint16_t c) {
    if (c < 0x20u) return 1;
    switch (c) {
    case '\\':
    case '/':
    case ':':
    case '*':
    case '?':
    case '"':
    case '<':
    case '>':
    case '|':
        return 1;
    default:
        return 0;
    }
}

static int validate_fat_name_w(const uint16_t *raw_w,
                               uint16_t *clean_w,
                               size_t max_chars,
                               char *err_msg,
                               size_t err_sz) {
    if (!raw_w || !clean_w || max_chars < 2) {
        if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Invalid name");
        return -1;
    }

    /* Skip leading spaces */
    size_t start = 0;
    while (raw_w[start] == ' ') start++;

    size_t len = dm5_utf16_len(raw_w + start);
    /* Trim trailing spaces and dots (illegal on FAT) */
    while (len > 0 && (raw_w[start + len - 1] == ' ' || raw_w[start + len - 1] == '.')) {
        len--;
    }

    if (len == 0) {
        if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Name cannot be empty");
        return -1;
    }
    if (len >= FMODE_MAX_NAME || len >= max_chars) {
        if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Name too long");
        return -1;
    }

    for (size_t i = 0; i < len; i++) {
        uint16_t c = raw_w[start + i];
        if (is_fat_invalid_char(c)) {
            if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Invalid character");
            return -1;
        }
        clean_w[i] = c;
    }
    clean_w[len] = 0;

    if (is_protected_name_w(clean_w, g_depth)) {
        if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Reserved name");
        return -1;
    }

    /* Verify resulting full path stays within firmware fat_*_w 255-char UTF-16 limit */
    size_t full_len = dm5_utf16_len(g_cur_dir_w) + 1u + len;
    if (full_len > 255u) {
        if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Name too long");
        return -1;
    }
    return 0;
}

static void build_child_path_bs_w(uint16_t *out_w, size_t max_chars, const uint16_t *name_w) {
    dm5_utf16_copy(out_w, max_chars, g_cur_dir_w);
    dm5_utf16_append_ascii(out_w, max_chars, "\\");
    dm5_utf16_append(out_w, max_chars, name_w);
    dm5_path_slashes_to_backslashes(out_w);
}

int fs_browser_create_folder(const uint16_t *name_w, int *out_new_idx, char *err_msg, size_t err_sz) {
    if (g_depth == 0 || !is_safe_user_path_w(g_cur_dir_w)) {
        if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Select a drive first");
        return -1;
    }

    static uint16_t clean_w[FMODE_MAX_NAME];
    if (validate_fat_name_w(name_w, clean_w, FMODE_MAX_NAME, err_msg, err_sz) != 0) {
        return -1;
    }

    build_child_path_bs_w(g_tmp_path_w, FMODE_MAX_PATH, clean_w);
    if (fat_stat_w(g_tmp_path_w, g_stat_buf) == 0) {
        if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Folder already exists");
        return -2;
    }

    int rc = fat_mkdir_w(g_tmp_path_w);
    if (rc != 0) {
        if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Create folder failed");
        return -3;
    }

    fs_browser_refresh();
    if (out_new_idx) {
        int idx = fs_browser_find_name(clean_w);
        *out_new_idx = (idx >= 0) ? idx : 0;
    }
    return 0;
}

int fs_browser_rename_entry(int idx, const uint16_t *new_name_w, int *out_new_idx, char *err_msg, size_t err_sz) {
    if (g_depth == 0 || idx < 0 || idx >= g_entry_count) {
        if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Cannot rename drive");
        return -1;
    }
    const FolderEntry *e = &g_entries[idx];
    if (e->is_drive || is_protected_name_w(e->name_w, g_depth)) {
        if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Protected item");
        return -1;
    }

    static uint16_t clean_w[FMODE_MAX_NAME];
    if (validate_fat_name_w(new_name_w, clean_w, FMODE_MAX_NAME, err_msg, err_sz) != 0) {
        return -1;
    }

    /* Exact match (including case): no-op success */
    if (dm5_utf16_cmp(e->name_w, clean_w) == 0) {
        if (out_new_idx) *out_new_idx = idx;
        return 0;
    }

    static uint16_t old_path_w[FMODE_MAX_PATH];
    static uint16_t new_path_w[FMODE_MAX_PATH];
    build_child_path_bs_w(old_path_w, FMODE_MAX_PATH, e->name_w);
    build_child_path_bs_w(new_path_w, FMODE_MAX_PATH, clean_w);

    if (dm5_utf16_len(old_path_w) > 255u || dm5_utf16_len(new_path_w) > 255u) {
        if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Name too long");
        return -1;
    }

    int rc;
    if (dm5_utf16_casecmp(e->name_w, clean_w) == 0) {
        /* Case-only rename on FAT32: route via a unique temporary name so directory case updates. */
        static uint16_t tmp_name_w[16];
        static uint16_t tmp_path_w[FMODE_MAX_PATH];
        int found_tmp = 0;
        for (int n = 1; n <= 99; n++) {
            char tmp_a[16];
            update_snprintf(tmp_a, sizeof(tmp_a), "__DM5R%02d", n);
            dm5_ascii_to_utf16(tmp_name_w, 16, tmp_a);
            build_child_path_bs_w(tmp_path_w, FMODE_MAX_PATH, tmp_name_w);
            if (dm5_utf16_len(tmp_path_w) <= 255u && fat_stat_w(tmp_path_w, g_stat_buf) != 0) {
                found_tmp = 1;
                break;
            }
        }
        if (!found_tmp) {
            if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Rename failed");
            return -2;
        }
        rc = fat_rename_w(old_path_w, tmp_path_w);
        if (rc != 0) {
            if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Rename failed");
            return -3;
        }
        rc = fat_rename_w(tmp_path_w, new_path_w);
        if (rc != 0) {
            /* Best-effort rollback to original name */
            fat_rename_w(tmp_path_w, old_path_w);
            if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Rename failed");
            return -3;
        }
    } else {
        if (fat_stat_w(new_path_w, g_stat_buf) == 0) {
            if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Name already exists");
            return -2;
        }
        rc = fat_rename_w(old_path_w, new_path_w);
        if (rc != 0) {
            if (err_msg && err_sz) update_snprintf(err_msg, err_sz, "Rename failed");
            return -3;
        }
    }

    fs_browser_refresh();
    if (out_new_idx) {
        int new_idx = fs_browser_find_name(clean_w);
        *out_new_idx = (new_idx >= 0) ? new_idx : 0;
    }
    return 0;
}

static int is_dir_empty_w(const uint16_t *dir_path_w) {
    static uint16_t pat_w[FMODE_MAX_PATH];
    dm5_utf16_copy(pat_w, FMODE_MAX_PATH, dir_path_w);
    dm5_utf16_append_ascii(pat_w, FMODE_MAX_PATH, "/*");
    dm5_memset(&g_find_ctx, 0, sizeof(g_find_ctx));
    int rc = fat_find_first_w(pat_w, 0x37, &g_find_ctx);
    if (rc != 0) return 1;

    int empty = 1;
    do {
        const uint16_t *nm = (g_find_ctx.lfn_w[0] != 0) ? g_find_ctx.lfn_w : g_find_ctx.short_name_w;
        int is_dot = (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0)));
        if (!is_dot) {
            empty = 0;
            break;
        }
        rc = fat_find_next_w(&g_find_ctx);
    } while (rc == 0);
    fat_find_close_w(&g_find_ctx);
    return empty;
}

int fs_browser_delete_entry(int idx, char *err_msg, size_t err_sz) {
    if (g_depth == 0 || idx < 0 || idx >= g_entry_count) {
        update_snprintf(err_msg, err_sz, "Cannot delete drive");
        return -1;
    }
    const FolderEntry *e = &g_entries[idx];
    if (e->is_drive || is_protected_name_w(e->name_w, g_depth)) {
        update_snprintf(err_msg, err_sz, "Protected item");
        return -1;
    }
    if (fs_browser_build_entry_path_w(idx, g_tmp_path_w, FMODE_MAX_PATH) != 0) {
        update_snprintf(err_msg, err_sz, "Invalid path");
        return -1;
    }
    if (e->is_dir && !is_dir_empty_w(g_tmp_path_w)) {
        update_snprintf(err_msg, err_sz, "Folder not empty");
        return -2;
    }

    dm5_path_slashes_to_backslashes(g_tmp_path_w);
    int rc = e->is_dir ? fat_rmdir_w(g_tmp_path_w) : fat_unlink_w(g_tmp_path_w);
    if (rc != 0) {
        update_snprintf(err_msg, err_sz, "Delete failed");
        return -3;
    }
    fs_browser_refresh();
    return 0;
}

void fs_browser_format_storage_info(char *out, size_t out_sz) {
    char drv = (g_drive_letter == 'D') ? 'D' : 'C';
    uint32_t info[3] = { 0, 0, 0 };
    int rc = fw_fsremain((int)drv, info);
    if (rc == 0 && info[2] > 0) {
        /* info[0]=free clusters, info[1]=total clusters, info[2]=bytes/cluster (or KB) */
        uint32_t free_mb = (uint32_t)(((uint64_t)info[0] * (uint64_t)info[2]) / (1024u * 1024u));
        update_snprintf(out, out_sz, "Drive %c has %u megabytes free", drv, (unsigned)free_mb);
    } else {
        update_snprintf(out, out_sz, "Drive %c ready", drv);
    }
}
