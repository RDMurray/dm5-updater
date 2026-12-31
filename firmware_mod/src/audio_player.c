#include "rb_player.h"

/* Verified system controller & codec globals from FUN_3013e000 */
#define DM5_SYSCNT_FLG_ID_ADDR    ((volatile int *)0x30da8eb8)
#define DM5_CODEC_SR_CACHE_ADDR   ((volatile uint16_t *)0x30dab772)

/* AudCtrlRenderFile options struct (verified from FUN_3013e000 stack layout uStack_4c..auStack_3a) */
typedef struct __attribute__((packed)) {
    uint32_t flags;     /* +0x00: 0x1F */
    uint32_t reserved;  /* +0x04: 0 */
    uint16_t opt1;      /* +0x08: fw_play_opt_get1() */
    uint16_t speed;     /* +0x0A: playback speed (<= 100 here; >100 set via AudCtrlSetSpeed) */
    uint16_t opt3;      /* +0x0C: fw_play_opt_get2() (2 -> 3) */
    uint16_t opt4;      /* +0x0E: fw_play_opt_get3() */
    uint16_t opt5;      /* +0x10: fw_play_opt_get4() */
    uint16_t eq[7];     /* +0x12..+0x1F: 7-band EQ */
} AudCtrlOpts;

typedef struct {
    void    *exinf;
    uint32_t mbxatr;
} TkCmbx;

static int      g_using_rb = 0;
static AudioFmt g_dsp_fmt = AUDIO_FMT_NONE;
static uint32_t g_dsp_sr = 44100u;
static uint32_t g_dsp_hw_sr = 44100u;
static uint32_t g_dsp_duration_ms = 0u;

static void    *g_play_handle = NULL;
static int      g_play_mbx = 0;
static int      g_play_paused = 0;
static int      g_syscnt_locked = 0;
static int      g_vol_dirty = 0;
static uint32_t g_elapsed_sec = 0;
static uint64_t g_cur_pos_ms = 0;
static uint16_t g_play_path_w[FMODE_MAX_PATH];
static uint16_t g_restart_path_w[FMODE_MAX_PATH];
static AudCtrlOpts g_play_opts;

static void ensure_play_mbx(void) {
    if (g_play_mbx <= 0) {
        TkCmbx cmbx;
        cmbx.exinf = NULL;
        cmbx.mbxatr = 0; /* TA_TFIFO | TA_MFIFO */
        int id = tk_cre_mbx(&cmbx);
        if (id > 0) {
            g_play_mbx = id;
        }
    }
}

static void drain_play_mbx(void) {
    if (g_play_mbx <= 0) return;
    void *msg = NULL;
    while (tk_rcv_mbx(g_play_mbx, &msg, 0) == 0) {
        /* Drain any stale messages */
    }
}

static void populate_play_opts(AudCtrlOpts *o) {
    dm5_memset(o, 0, sizeof(*o));
    o->flags = 0x1Fu;
    o->reserved = 0;
    o->opt1 = (uint16_t)fw_play_opt_get1();
    int spd = fw_play_opt_speed();
    o->speed = (spd > 0 && spd <= 100) ? (uint16_t)spd : 100u;
    int o3 = fw_play_opt_get2();
    if (o3 == 2) o3 = 3;
    o->opt3 = (uint16_t)o3;
    o->opt4 = (uint16_t)fw_play_opt_get3();
    o->opt5 = (uint16_t)fw_play_opt_get4();
}

static int should_use_rockbox(AudioFmt fmt) {
    if (fmt == AUDIO_FMT_WMA) {
        return 0; /* WMA always stays on stock SPXK701 DSP */
    }
    if (fmt == AUDIO_FMT_MP3) {
        return (fmode_cfg_get_mp3_decoder() == MP3_DEC_ROCKBOX) ? 1 : 0;
    }
    /* WAV, AIFF, FLAC, OGG, OPUS, M4A/AAC/ALAC, WavPack -> Rockbox streaming engine */
    return 1;
}

static int dsp_play_stop(void) {
    if (g_play_handle) {
        AudCtrlStop(g_play_handle);
        AudCtrlCloseHandle(g_play_handle);
        g_play_handle = NULL;
    }
    g_play_paused = 0;
    g_elapsed_sec = 0;
    g_cur_pos_ms = 0;
    g_dsp_duration_ms = 0u;
    dm5_set_led(DM5_LED_PLAY_PIN, 0);
    drain_play_mbx();

    if (g_syscnt_locked) {
        /* Restore 44.1 kHz clock and release system controller (mirrors FUN_3013e000 teardown) */
        fw_codec_clk_lock(1);
        if (*DM5_CODEC_SR_CACHE_ADDR != 44100u) {
            *DM5_CODEC_SR_CACHE_ADDR = 44100u;
            AudCtrlSetCodecClock(1, 44100u);
        }
        fw_codec_clk_lock(0);

        uint32_t flgptn = 0;
        fw_syscnt_notify(1, 2u);
        int flgid = *DM5_SYSCNT_FLG_ID_ADDR;
        if (flgid > 0) {
            tk_wai_flg(flgid, 0x10u, 0x11u, &flgptn, 3000);
        }
        g_syscnt_locked = 0;
    }
    return 0;
}

static int dsp_play_start_at(const uint16_t *utf16_path, AudioFmt fmt, uint32_t start_pos_ms) {
    /* 1. Silence Voice Guidance before taking DSP/codec ownership */
    fmode_tts_stop();
    ensure_play_mbx();
    drain_play_mbx();

    /* 2. Probe sample rate & duration so 48 kHz DSP MP3s get the right clock and seek bounds work */
    uint32_t file_sr = 44100u;
    uint32_t dur_ms = 0u;
    if (fmt == AUDIO_FMT_MP3) {
        RbTrackMeta m;
        if (rb_probe_track(utf16_path, AUDIO_FMT_MP3, &m) == 0) {
            if (m.frequency > 0u) file_sr = m.frequency;
            dur_ms = m.length_ms;
        }
    } else if (fmt == AUDIO_FMT_WMA) {
        dur_ms = rb_probe_wma_duration_ms(utf16_path);
    }
    uint32_t hw_sr = (file_sr == 48000u) ? 48000u : 44100u;
    int clk_mode = (hw_sr == 48000u) ? 0 : 1;
    g_dsp_fmt = fmt;
    g_dsp_sr = file_sr;
    g_dsp_hw_sr = hw_sr;
    g_dsp_duration_ms = dur_ms;

    /* 3. System controller playback lock handshake (mirrors FUN_3013e000) */
    uint32_t flgptn = 0;
    fw_syscnt_notify(1, 0x20000u);
    int flgid = *DM5_SYSCNT_FLG_ID_ADDR;
    if (flgid > 0) {
        tk_wai_flg(flgid, 1u, 0x11u, &flgptn, 3000);
    }
    g_syscnt_locked = 1;

    /* 4. Configure matching 44.1 kHz / 48 kHz codec clock */
    fw_codec_clk_lock(1);
    if (*DM5_CODEC_SR_CACHE_ADDR != (uint16_t)hw_sr) {
        *DM5_CODEC_SR_CACHE_ADDR = (uint16_t)hw_sr;
        AudCtrlSetCodecClock(clk_mode, hw_sr);
    }
    fw_codec_clk_lock(0);

    /* 5. Normalize path to backslashes and open via DTBase-free AudCtrlRenderFile */
    dm5_utf16_copy(g_play_path_w, FMODE_MAX_PATH, utf16_path);
    dm5_path_slashes_to_backslashes(g_play_path_w);
    populate_play_opts(&g_play_opts);

    void *handle = NULL;
    int rc = AudCtrlRenderFile(g_play_path_w, g_play_mbx, &g_play_opts, &handle);
    if (rc != 0 || handle == NULL) {
        dsp_play_stop();
        return -2;
    }

    g_play_handle = handle;
    g_play_paused = 0;
    g_elapsed_sec = 0;
    g_cur_pos_ms = 0;

    if (start_pos_ms > 0u) {
        if (g_dsp_duration_ms > 500u && start_pos_ms >= g_dsp_duration_ms) {
            start_pos_ms = g_dsp_duration_ms - 500u;
        }
        if (AudCtrlSetPosition(g_play_handle, NULL, start_pos_ms, 0u) == 0) {
            g_cur_pos_ms = (uint64_t)start_pos_ms;
            g_elapsed_sec = start_pos_ms / 1000u;
        }
    }

    rc = AudCtrlRun(g_play_handle);
    if (rc != 0) {
        dsp_play_stop();
        return -3;
    }

    /* Apply >100% playback speed if configured */
    int spd = fw_play_opt_speed();
    if (spd > 100 && spd <= 200) {
        AudCtrlSetSpeed(g_play_handle, spd);
    }

    dm5_set_led(DM5_LED_PLAY_PIN, 1);
    return 0;
}

int fmode_play_start_at(const uint16_t *utf16_path, uint32_t start_pos_ms) {
    if (!utf16_path || utf16_path[0] == 0) return -1;

    fmode_play_stop();

    AudioFmt fmt = fs_detect_audio_fmt(utf16_path);
    if (should_use_rockbox(fmt)) {
        g_using_rb = 1;
        int rc = rb_player_start_at(utf16_path, fmt, start_pos_ms);
        if (rc != 0) {
            g_using_rb = 0;
        }
        return rc;
    }

    g_using_rb = 0;
    return dsp_play_start_at(utf16_path, fmt, start_pos_ms);
}

int fmode_play_start(const uint16_t *utf16_path) {
    return fmode_play_start_at(utf16_path, 0u);
}

int fmode_play_toggle_pause(void) {
    if (g_using_rb) {
        return rb_player_toggle_pause();
    }
    if (!g_play_handle) return -1;
    if (g_play_paused) {
        fmode_tts_stop();
        if (AudCtrlRun(g_play_handle) == 0) {
            g_play_paused = 0;
            dm5_set_led(DM5_LED_PLAY_PIN, 1);
        }
    } else {
        if (AudCtrlPause(g_play_handle) == 0) {
            g_play_paused = 1;
            dm5_set_led(DM5_LED_PLAY_PIN, 0);
        }
    }
    return 0;
}

int fmode_play_get_volume(void) {
    int vol = fw_play_opt_get1();
    if (vol < 0) vol = 0;
    if (vol > 30) vol = 30;
    return vol;
}

void fmode_play_set_volume(int vol) {
    if (vol < 0) vol = 0;
    if (vol > 30) vol = 30;
    fw_set_volume((uint32_t)vol, 0);
    if (g_using_rb) {
        rb_player_set_volume(vol);
    } else if (g_play_handle) {
        AudCtrlSetVolume(g_play_handle, (uint32_t)vol);
    }
    g_vol_dirty = 1;
}

void fmode_play_flush_volume(void) {
    if (g_vol_dirty) {
        fw_save_params();
        g_vol_dirty = 0;
    }
}

uint64_t fmode_play_pos_ms(void) {
    if (g_using_rb) {
        return rb_player_pos_ms();
    }
    if (!g_play_handle) return 0;
    uint64_t pos_ms = 0;
    if (AudCtrlGetPosition(g_play_handle, &pos_ms) == 0) {
        g_cur_pos_ms = pos_ms;
        g_elapsed_sec = (uint32_t)dm5_udiv64(g_cur_pos_ms, 1000u);
    }
    return g_cur_pos_ms;
}

int fmode_play_restart(void) {
    if (g_using_rb) {
        return rb_player_restart();
    }
    if (!g_play_handle) return -1;
    int rc = AudCtrlSetPosition(g_play_handle, NULL, 0u, 0u);
    if (rc == 0) {
        g_cur_pos_ms = 0;
        g_elapsed_sec = 0;
        return 0;
    }
    /* Fallback: reopen same file from 0:00 if codec rejected live seek */
    int was_paused = g_play_paused;
    dm5_utf16_copy(g_restart_path_w, FMODE_MAX_PATH, g_play_path_w);
    rc = fmode_play_start(g_restart_path_w);
    if (rc == 0 && was_paused) {
        fmode_play_toggle_pause();
    }
    return rc;
}

int fmode_play_seek_to_ms(uint32_t target_ms) {
    if (g_using_rb) {
        return rb_player_seek_to_ms(target_ms);
    }
    if (!g_play_handle) return -1;
    if (g_dsp_duration_ms > 500u && target_ms >= g_dsp_duration_ms) {
        target_ms = g_dsp_duration_ms - 500u;
    }
    int rc = AudCtrlSetPosition(g_play_handle, NULL, target_ms, 0u);
    if (rc == 0) {
        g_cur_pos_ms = (uint64_t)target_ms;
        g_elapsed_sec = target_ms / 1000u;
    }
    return rc;
}

int fmode_play_seek_delta_ms(int delta_ms) {
    if (g_using_rb) {
        return rb_player_seek_delta_ms(delta_ms);
    }
    if (!g_play_handle) return -1;
    uint64_t pos_ms = fmode_play_pos_ms();
    int64_t target = (int64_t)pos_ms + (int64_t)delta_ms;
    if (target < 0) target = 0;
    return fmode_play_seek_to_ms((uint32_t)target);
}

uint32_t fmode_play_duration_ms(void) {
    if (g_using_rb) {
        return rb_player_duration_ms();
    }
    return g_dsp_duration_ms;
}

void fmode_play_set_seek_mode(int active) {
    if (g_using_rb) {
        rb_player_set_seek_mode(active);
    }
}

uint32_t fmode_play_probe_duration_ms(const uint16_t *utf16_path) {
    if (!utf16_path || utf16_path[0] == 0) return 0u;
    AudioFmt fmt = fs_detect_audio_fmt(utf16_path);
    return rb_probe_audio_duration_ms(utf16_path, fmt);
}

int fmode_play_stop(void) {
    if (g_using_rb) {
        rb_player_stop();
        g_using_rb = 0;
    }
    return dsp_play_stop();
}

int fmode_play_is_active(void) {
    if (g_using_rb) {
        return rb_player_is_active();
    }
    return g_play_handle != NULL;
}

int fmode_play_is_paused(void) {
    if (g_using_rb) {
        return rb_player_is_paused();
    }
    return g_play_handle != NULL && g_play_paused;
}

void fmode_play_poll_tick(void) {
    if (g_using_rb) {
        rb_player_poll_tick();
        if (!rb_player_is_active()) {
            g_using_rb = 0;
        }
        return;
    }
    if (!g_play_handle) return;

    /* Check async EOF / error notification on mailbox (non-blocking) */
    if (g_play_mbx > 0) {
        void *msg = NULL;
        if (tk_rcv_mbx(g_play_mbx, &msg, 0) == 0 && msg != NULL) {
            dsp_play_stop();
            return;
        }
    }

    if (!g_play_paused) {
        uint64_t pos_ms = 0;
        if (AudCtrlGetPosition(g_play_handle, &pos_ms) == 0) {
            g_cur_pos_ms = pos_ms;
            g_elapsed_sec = (uint32_t)dm5_udiv64(g_cur_pos_ms, 1000u);
        } else {
            g_elapsed_sec++;
        }
    }
}

uint32_t fmode_play_elapsed_sec(void) {
    if (g_using_rb) {
        return rb_player_elapsed_sec();
    }
    return g_elapsed_sec;
}

void fmode_play_format_info(char *out, size_t out_sz) {
    if (g_using_rb) {
        rb_player_format_info(out, out_sz);
        return;
    }
    const char *cname = (g_dsp_fmt == AUDIO_FMT_MP3) ? "MP3" :
                        (g_dsp_fmt == AUDIO_FMT_WMA) ? "WMA" : "DSP";
    update_snprintf(
        out, out_sz,
        "playinfo: backend=dsp codec=%s sr=%u hw_sr=%u pos_ms=%u dur_ms=%u active=%d paused=%d",
        cname, (unsigned)g_dsp_sr, (unsigned)g_dsp_hw_sr,
        (unsigned)g_cur_pos_ms, (unsigned)g_dsp_duration_ms,
        g_play_handle != NULL ? 1 : 0, g_play_paused);
}

void fmode_play_format_speech(char *out, size_t out_sz) {
    if (g_using_rb) {
        rb_player_format_speech(out, out_sz);
        return;
    }
    const char *cname = (g_dsp_fmt == AUDIO_FMT_MP3) ? "MP3" :
                        (g_dsp_fmt == AUDIO_FMT_WMA) ? "WMA" : "Audio";
    update_snprintf(out, out_sz, "%s, DSP", cname);
}
