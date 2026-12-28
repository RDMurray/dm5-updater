#include "folder_mode.h"

/* Verified recording quality lookup table from FUN_301b94b8 @ 0x304347e8 */
typedef struct {
    uint16_t mode_id;
    uint16_t bitrate_kbps; /* or bits-per-sample (16) for WAV */
    uint32_t samplerate_hz;
    uint32_t channels;
} RecQualityRow;

static const RecQualityRow g_wav_modes[3] = {
    { 0x0035, 16, 96000, 2 },
    { 0x0033, 16, 48000, 2 },
    { 0x0031, 16, 44100, 2 },
};
static const RecQualityRow g_wma_modes[6] = {
    { 0x0013, 128, 44100, 2 },
    { 0x0011,  64, 44100, 2 },
    { 0x0017,  32, 22050, 2 },
    { 0x0010,  32, 44100, 1 },
    { 0x0016,  16, 22050, 1 },
    { 0x0014,   8,  8000, 1 },
};
static const RecQualityRow g_mp3_modes[4] = {
    { 0x0047, 320, 44100, 2 },
    { 0x0045, 256, 44100, 2 },
    { 0x0043, 192, 44100, 2 },
    { 0x0041, 128, 44100, 2 },
};

/* Static buffers in overlay .bss (zero stack pressure on USRAPP or AudEnc!) */
static AudEncStartReq g_rec_req;
static int            g_rec_active = 0;
static int            g_rec_paused = 0;
static uint32_t       g_rec_elapsed_sec = 0;

/* Unicode folder lossless override consumed by hook_audenc_fopen (0x3016f742) */
static volatile int   g_rec_utf16_override_active = 0;
static uint16_t       g_rec_full_path_w[FMODE_MAX_PATH];
static uint16_t       g_rec_saved_name_w[FMODE_MAX_NAME];
static uint16_t       g_rec_probe_w[FMODE_MAX_PATH];
static uint8_t        g_rec_stat_buf[128];

/* Hook replacing FUN_3016f742(int audenc_ctx): opens output file for AudEnc.
 * When recording from Folder Mode, uses g_rec_full_path_w directly so arbitrary
 * Unicode / CJK / accented folder paths are 100% lossless.
 * When stock Recorder mode records, reproduces exact stock FUN_3016f742 behavior.
 */
__attribute__((used))
void *hook_audenc_fopen(int param_1) {
    static const uint16_t mode_w[] = { 'w', 0 };
    if (g_rec_utf16_override_active && g_rec_full_path_w[0] != 0) {
        return firmware_wfopen(g_rec_full_path_w, mode_w);
    }

    /* Stock FUN_3016f742 fallback (uses static .bss buffers, safe on AudEnc task) */
    static uint16_t stock_path_w[260];
    static uint16_t stock_file_w[128];
    const char *dir_a  = (const char *)(param_1 + 0x6E);
    const char *file_a = (const char *)(param_1 + 0x2E);

    dm5_memset(stock_path_w, 0, sizeof(stock_path_w));
    dm5_memset(stock_file_w, 0, sizeof(stock_file_w));
    fw_str_to_utf16(stock_path_w, dir_a, 0x200, 0x200, 0);
    dm5_utf16_append_ascii(stock_path_w, 260, "\\");
    fw_str_to_utf16(stock_file_w, file_a, 0x80, 0x80, 0);
    dm5_utf16_append(stock_path_w, 260, stock_file_w);
    return firmware_wfopen(stock_path_w, mode_w);
}

static void resolve_user_rec_settings(
    uint16_t *out_fmt,
    uint32_t *out_br_kbps,
    uint32_t *out_sr_hz,
    uint16_t *out_ch,
    const char **out_ext)
{
    uint32_t ufmt = fw_get_user_rec_format();
    if (ufmt == 0) {
        /* WAV / Linear PCM */
        uint32_t q = fw_get_rec_wav_cfg();
        const RecQualityRow *row = &g_wav_modes[2]; /* Default 44.1kHz stereo */
        for (int i = 0; i < 3; i++) {
            if (g_wav_modes[i].mode_id == (uint16_t)q) {
                row = &g_wav_modes[i];
                break;
            }
        }
        *out_fmt = 4;
        *out_br_kbps = row->bitrate_kbps;
        *out_sr_hz = row->samplerate_hz;
        *out_ch = (uint16_t)row->channels;
        *out_ext = "wav";
    } else if (ufmt == 1) {
        /* WMA */
        uint32_t q = fw_get_rec_wma_cfg();
        const RecQualityRow *row = &g_wma_modes[1]; /* Default 64kbps 44.1kHz */
        for (int i = 0; i < 6; i++) {
            if (g_wma_modes[i].mode_id == (uint16_t)q) {
                row = &g_wma_modes[i];
                break;
            }
        }
        *out_fmt = 1;
        *out_br_kbps = row->bitrate_kbps;
        *out_sr_hz = row->samplerate_hz;
        *out_ch = (uint16_t)row->channels;
        *out_ext = "wma";
    } else {
        /* MP3 */
        uint32_t q = fw_get_rec_mp3_cfg();
        const RecQualityRow *row = &g_mp3_modes[3]; /* Default 128kbps 44.1kHz */
        for (int i = 0; i < 4; i++) {
            if (g_mp3_modes[i].mode_id == (uint16_t)q) {
                row = &g_mp3_modes[i];
                break;
            }
        }
        *out_fmt = 2;
        *out_br_kbps = row->bitrate_kbps;
        *out_sr_hz = row->samplerate_hz;
        *out_ch = (uint16_t)row->channels;
        *out_ext = "mp3";
    }
}

static int pick_next_rec_filename(const uint16_t *dir_w, const char *ext, char *out_name, size_t out_sz) {
    /* Read RTC datetime (fallback to 260101 if RTC struct is empty/zero) */
    uint16_t dt[8];
    dm5_memset(dt, 0, sizeof(dt));
    fw_rtc_get_datetime(dt);
    unsigned yy = (dt[0] >= 2000 && dt[0] <= 2099) ? (unsigned)(dt[0] - 2000) : 26u;
    unsigned mm = (dt[1] >= 1 && dt[1] <= 12) ? (unsigned)dt[1] : 1u;
    unsigned dd = (dt[2] >= 1 && dt[2] <= 31) ? (unsigned)dt[2] : 1u;

    for (unsigned seq = 1; seq <= 9999; seq++) {
        update_snprintf(out_name, out_sz, "%02u%02u%02u-%04u.%s", yy, mm, dd, seq, ext);
        dm5_utf16_copy(g_rec_probe_w, FMODE_MAX_PATH, dir_w);
        dm5_utf16_append_ascii(g_rec_probe_w, FMODE_MAX_PATH, "\\");
        dm5_utf16_append_ascii(g_rec_probe_w, FMODE_MAX_PATH, out_name);
        dm5_path_slashes_to_backslashes(g_rec_probe_w);

        if (fat_stat_w(g_rec_probe_w, g_rec_stat_buf) != 0) {
            dm5_utf16_copy(g_rec_full_path_w, FMODE_MAX_PATH, g_rec_probe_w);
            dm5_ascii_to_utf16(g_rec_saved_name_w, FMODE_MAX_NAME, out_name);
            return 0;
        }
    }
    return -1;
}

int fmode_rec_start(
    const uint16_t *dir_w,
    const char *dir_83,
    char drive_letter,
    char *err_msg,
    size_t err_sz)
{
    if (err_msg && err_sz > 0) err_msg[0] = '\0';
    if (!dir_w || dir_w[0] == 0) {
        if (err_msg) update_snprintf(err_msg, err_sz, "Select a folder first");
        return -1;
    }
    if (drive_letter != 'C' && drive_letter != 'D') {
        if (err_msg) update_snprintf(err_msg, err_sz, "Invalid drive");
        return -1;
    }
    if (drive_letter == 'D' && !fs_is_sd_mounted()) {
        if (err_msg) update_snprintf(err_msg, err_sz, "SD card not mounted");
        return -1;
    }

    /* 1. Verify free space via fsremain (>= 2 MiB required) */
    uint32_t free_info[3] = { 0, 0, 0 };
    uint64_t free_bytes = 64ull * 1024ull * 1024ull;
    if (fw_fsremain((int)drive_letter, free_info) == 0 && free_info[2] > 0) {
        free_bytes = (uint64_t)free_info[0] * (uint64_t)free_info[2];
        if (free_bytes < 2ull * 1024ull * 1024ull) {
            if (err_msg) update_snprintf(err_msg, err_sz, "Not enough space");
            return -2;
        }
    }

    /* 2. Resolve user's recording format/quality settings */
    uint16_t fmt = 2, ch = 2;
    uint32_t br_kbps = 128, sr_hz = 44100;
    const char *ext = "mp3";
    resolve_user_rec_settings(&fmt, &br_kbps, &sr_hz, &ch, &ext);

    /* 3. Generate collision-free filename in target directory */
    char fname[0x40];
    if (pick_next_rec_filename(dir_w, ext, fname, sizeof(fname)) != 0) {
        if (err_msg) update_snprintf(err_msg, err_sz, "Folder full");
        return -3;
    }

    /* 4. Compute safe max_time_sec from free space */
    uint32_t bytes_per_sec = (fmt == 4)
        ? (sr_hz * (uint32_t)ch * 2u)
        : ((br_kbps * 1000u) / 8u);
    if (bytes_per_sec < 1000u) bytes_per_sec = 16000u;
    uint64_t max_sec = dm5_udiv64(free_bytes, (uint64_t)bytes_per_sec);
    if (max_sec < 10u) max_sec = 10u;
    if (max_sec > 36000u) max_sec = 36000u;

    /* 5. Populate AudEncStartReq (0x168 bytes) */
    dm5_memset(&g_rec_req, 0, sizeof(g_rec_req));
    g_rec_req.max_time_sec = max_sec;
    g_rec_req.bitrate_kbps = br_kbps;
    g_rec_req.samplerate_hz = sr_hz;
    g_rec_req.channels = ch;
    g_rec_req.format = fmt;
    g_rec_req.sub_opt1 = 0;
    g_rec_req.sub_opt2 = 0;

    size_t flen = dm5_strlen(fname);
    if (flen >= sizeof(g_rec_req.filename)) flen = sizeof(g_rec_req.filename) - 1;
    dm5_memcpy(g_rec_req.filename, fname, flen);
    g_rec_req.filename[flen] = '\0';

    if (dir_83 && dir_83[0]) {
        size_t plen = dm5_strlen(dir_83);
        if (plen >= sizeof(g_rec_req.pathname)) plen = sizeof(g_rec_req.pathname) - 1;
        dm5_memcpy(g_rec_req.pathname, dir_83, plen);
        g_rec_req.pathname[plen] = '\0';
        for (size_t i = 0; i < plen; i++) {
            if (g_rec_req.pathname[i] == '/') g_rec_req.pathname[i] = '\\';
        }
    }

    /* 6. Stop TTS, arm UTF-16 lossless path override, and start AudRec! */
    fmode_tts_stop();
    g_rec_utf16_override_active = 1;

    int rc = AudRec_Start(&g_rec_req);
    if (rc != 0) {
        g_rec_utf16_override_active = 0;
        if (err_msg) update_snprintf(err_msg, err_sz, "Recording start failed");
        return -4;
    }

    g_rec_active = 1;
    g_rec_paused = 0;
    g_rec_elapsed_sec = 0;
    dm5_set_led(DM5_LED_REC_PIN, 1);
    return 0;
}

int fmode_rec_toggle_pause(void) {
    if (!g_rec_active) return -1;
    uint64_t t = 0;
    if (g_rec_paused) {
        if (AudRec_Resume(&t) == 0) {
            g_rec_paused = 0;
            dm5_set_led(DM5_LED_REC_PIN, 1);
        }
    } else {
        if (AudRec_Pause(&t) == 0) {
            g_rec_paused = 1;
            dm5_set_led(DM5_LED_REC_PIN, 0);
        }
    }
    return 0;
}

int fmode_rec_stop(uint16_t *out_saved_name_w, size_t max_chars) {
    if (!g_rec_active) return 0;
    uint64_t final_time = 0;
    /* CRITICAL: mode = 0x80 stops/finalizes file and calls FUN_301ba1a0(),
     * cleanly skipping DTBase registration (FUN_301b99ae)! */
    AudRec_Stop(&final_time, 0x80);
    g_rec_utf16_override_active = 0;
    g_rec_active = 0;
    g_rec_paused = 0;
    g_rec_elapsed_sec = 0;
    dm5_set_led(DM5_LED_REC_PIN, 0);

    if (out_saved_name_w && max_chars > 0) {
        dm5_utf16_copy(out_saved_name_w, max_chars, g_rec_saved_name_w);
    }
    return 0;
}

int fmode_rec_is_active(void) {
    return g_rec_active;
}

int fmode_rec_is_paused(void) {
    return g_rec_active && g_rec_paused;
}

void fmode_rec_poll_tick(void) {
    if (g_rec_active && !g_rec_paused) {
        g_rec_elapsed_sec++;
    }
}

uint32_t fmode_rec_elapsed_sec(void) {
    return g_rec_elapsed_sec;
}
