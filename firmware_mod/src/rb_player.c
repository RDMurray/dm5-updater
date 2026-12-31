#include "rb_player.h"

/* Verified system controller & codec globals (same as audio_player.c & tts_stream.c) */
#define DM5_SYSCNT_FLG_ID_ADDR    ((volatile int *)0x30da8eb8)
#define DM5_CODEC_SR_CACHE_ADDR   ((volatile uint16_t *)0x30dab772)

/* Streaming PCM ring: 8 slots x 2048 stereo frames (8192 B each) = 64 KiB static in .bss */
#define RB_RING_SLOTS             8u
#define RB_SLOT_MAX_FRAMES        2048u

/* Dynamic per-session heap allocations from 26 MiB cached OS heap */
#define RB_FILE_BUF_BYTES         (128u * 1024u)
#define RB_CODEC_MEM_BYTES        (1024u * 1024u)
#define RB_WORKER_STACK_BYTES     (32u * 1024u)

/* T-Kernel event flag bits for worker lifecycle */
#define RB_FLG_START              (1u << 0)
#define RB_FLG_STOP               (1u << 1)
#define RB_FLG_IDLE               (1u << 2)
#define RB_FLG_RESUMED            (1u << 3)
#define RB_FLG_SEEK               (1u << 4)

/* T-Kernel wait modes */
#define TWF_ANDW                  0x00u
#define TWF_ORW                   0x01u
#define TWF_CLR                   0x10u

/* Rockbox DSP_SET_* & CODEC_ACTION_* constants (matching dsp_core.h & codecs.h) */
#define RB_DSP_SET_FREQUENCY      1
#define RB_DSP_SET_SAMPLE_DEPTH   2
#define RB_DSP_SET_STEREO_MODE    3
#define RB_CODEC_LOAD             0
#define RB_CODEC_UNLOAD           1
#define RB_CODEC_ACTION_HALT      (-1)
#define RB_CODEC_ACTION_NULL      0
#define RB_CODEC_ACTION_SEEK_TIME 1

typedef struct {
    void    *mbx_next;
    uint16_t pad4;
    uint16_t msg_type;
    uint16_t pad8;
    uint16_t pad10;
    void    *pcm_ptr;
    uint32_t byte_len;
    uint32_t eos_flag;
    uint32_t zero;
} RbAudCtrlPcmPkt;

_Static_assert(sizeof(RbAudCtrlPcmPkt) == 0x1C, "RbAudCtrlPcmPkt size mismatch");

typedef struct {
    RbAudCtrlPcmPkt   pkt;
    volatile uint32_t in_use;
    int16_t           pcm[RB_SLOT_MAX_FRAMES * 2u];
} RbRingSlot;

typedef struct {
    uint32_t flags;      /* +0x00: bit 0 = enable AUDSOD speed control */
    uint32_t out_flags;  /* +0x04 */
    uint16_t volume;     /* +0x08: 0..30 */
    uint16_t speed;      /* +0x0A: playback speed % */
    uint32_t reserved[5];/* +0x0C..+0x1F */
} RbStreamOpts;

typedef struct {
    void    *exinf;
    uint32_t mbxatr;
} RbTkCmbx;

extern void rb_shim_bind(void *fp, const RbTrackMeta *meta,
                         uint8_t *file_buf, size_t file_buf_cap,
                         uint8_t *codec_mem, size_t codec_mem_cap,
                         uint32_t start_pos_ms);
extern void rb_shim_unbind(void);

/* Static buffers & state in overlay .bss */
static RbRingSlot      g_ring[RB_RING_SLOTS];
static uint32_t        g_ring_head = 0;
static RbDspState      g_dsp;
static RbTrackMeta     g_meta;
static uint16_t        g_open_path_w[FMODE_MAX_PATH];

static int             g_worker_tsk = 0;
static int             g_worker_flg = 0;
static int             g_stream_mbx = 0;
static void           *g_stream_hdl = NULL;
static void           *g_file_fp = NULL;
static uint8_t        *g_file_buf = NULL;
static uint8_t        *g_codec_mem = NULL;

static int             g_syscnt_locked = 0;
static uint32_t        g_hw_sr = 44100u;
static volatile int    g_active = 0;
static volatile int    g_paused = 0;
static volatile int    g_stop_req = 0;
static volatile int    g_eof_reached = 0;
static volatile int    g_seek_pending = 0;
static volatile int    g_seek_mode = 0;
static volatile uint32_t g_seek_target_ms = 0;
static volatile uint32_t g_elapsed_ms = 0;
static volatile uint32_t g_chunks_pushed = 0;

/* Upstream completion callback registered on head AudCtrl component (vtable +0x28) */
static int rb_upstream_on_pkt_done(void *self, RbAudCtrlPcmPkt *pkt, int status) {
    (void)self;
    (void)status;
    if (pkt) {
        for (uint32_t i = 0; i < RB_RING_SLOTS; i++) {
            if (&g_ring[i].pkt == pkt) {
                g_ring[i].in_use = 0;
                break;
            }
        }
    }
    return 0;
}

static void * const g_rb_upstream_vtable[12] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    (void *)rb_upstream_on_pkt_done, /* +0x28 */
    0
};

typedef struct {
    void * const *vtable;
} RbUpstreamObj;

static RbUpstreamObj g_rb_upstream_obj = { g_rb_upstream_vtable };

static void reset_ring(void) {
    for (uint32_t i = 0; i < RB_RING_SLOTS; i++) {
        g_ring[i].in_use = 0;
    }
    g_ring_head = 0;
}

static void drain_stream_mbx(void) {
    if (g_stream_mbx <= 0) return;
    void *msg = NULL;
    while (tk_rcv_mbx(g_stream_mbx, &msg, 0) == 0) {
        if (msg && g_stream_hdl) {
            AudCtrlRelNotifyMsg(g_stream_hdl, msg);
        }
    }
}

static uint32_t count_in_use_slots(void) {
    uint32_t n = 0u;
    for (uint32_t i = 0; i < RB_RING_SLOTS; i++) {
        if (g_ring[i].in_use) n++;
    }
    return n;
}

static RbRingSlot *acquire_slot(int allow_seek_abort) {
    for (;;) {
        if (g_stop_req) return NULL;
        if (allow_seek_abort && g_seek_pending) return NULL;
        if (g_paused) {
            uint32_t ptn = 0;
            tk_wai_flg(g_worker_flg, RB_FLG_RESUMED | RB_FLG_STOP | RB_FLG_SEEK, TWF_ORW, &ptn, 50);
            continue;
        }
        /* During live audible cue/review, keep only 2 slots (~90 ms) buffered ahead of DAC
         * so each seek jump reaches the speaker rapidly without AudCtrlStop pops.
         */
        if (allow_seek_abort && g_seek_mode && count_in_use_slots() >= 2u) {
            tk_dly_tsk(5);
            continue;
        }
        RbRingSlot *slot = &g_ring[g_ring_head];
        if (!slot->in_use) {
            g_ring_head = (g_ring_head + 1u) % RB_RING_SLOTS;
            return slot;
        }
        tk_dly_tsk(5);
    }
}

static int emit_stereo_s16_cb(const int16_t *stereo_pcm, uint32_t frames, void *user) {
    (void)user;
    uint32_t off = 0;
    while (off < frames) {
        if (g_stop_req || g_seek_pending) return -1;
        RbRingSlot *slot = acquire_slot(1);
        if (!slot) return -1;

        uint32_t chunk = frames - off;
        if (chunk > RB_SLOT_MAX_FRAMES) chunk = RB_SLOT_MAX_FRAMES;
        dm5_memcpy(slot->pcm, stereo_pcm + off * 2u, chunk * 4u);

        dm5_memset(&slot->pkt, 0, sizeof(slot->pkt));
        slot->pkt.pcm_ptr  = slot->pcm;
        slot->pkt.byte_len = chunk * 4u;
        slot->pkt.eos_flag = 0u;
        slot->pkt.zero     = 0u;
        slot->in_use       = 1u;

        int rc = AudCtrlPushPcmBuffer(g_stream_hdl, &slot->pkt);
        if (rc != 0) {
            slot->in_use = 0u;
            return -1;
        }
        g_chunks_pushed++;
        off += chunk;
    }
    return 0;
}

/* ---- Callbacks invoked from rb_codec_shim.c on the worker task ---- */
int rb_player_emit_pcm(const void *ch1, const void *ch2, int count) {
    if (g_stop_req || g_seek_pending || count <= 0) return -1;
    return rb_dsp_process(&g_dsp, ch1, ch2, (uint32_t)count);
}

void rb_player_configure(int setting, intptr_t value) {
    if (setting == RB_DSP_SET_FREQUENCY) {
        if (value > 0) {
            rb_dsp_set_input_sr(&g_dsp, (uint32_t)value);
            g_meta.frequency = (uint32_t)value;
        }
    } else if (setting == RB_DSP_SET_SAMPLE_DEPTH) {
        rb_dsp_set_depth(&g_dsp, (int)value);
    } else if (setting == RB_DSP_SET_STEREO_MODE) {
        /* Rockbox: STEREO_INTERLEAVED=0, STEREO_NONINTERLEAVED=1, STEREO_MONO=2 */
        if (value == 0) rb_dsp_set_stereo_mode(&g_dsp, RB_STEREO_INTERLEAVED);
        else if (value == 1) rb_dsp_set_stereo_mode(&g_dsp, RB_STEREO_NONINTERLEAVED);
        else rb_dsp_set_stereo_mode(&g_dsp, RB_STEREO_MONO);
    }
}

long rb_player_get_command(intptr_t *param) {
    if (g_stop_req) {
        return RB_CODEC_ACTION_HALT;
    }
    while (g_paused && !g_stop_req && !g_seek_pending) {
        uint32_t ptn = 0;
        tk_wai_flg(g_worker_flg, RB_FLG_RESUMED | RB_FLG_STOP | RB_FLG_SEEK, TWF_ORW, &ptn, 50);
    }
    if (g_stop_req) {
        return RB_CODEC_ACTION_HALT;
    }
    if (g_seek_pending) {
        tk_clr_flg(g_worker_flg, ~RB_FLG_SEEK);
        uint32_t tgt = g_seek_target_ms;
        g_seek_pending = 0;
        rb_dsp_reset(&g_dsp);
        if (param) *param = (intptr_t)tgt;
        return RB_CODEC_ACTION_SEEK_TIME;
    }
    return RB_CODEC_ACTION_NULL;
}

void rb_player_seek_complete(void) {
    /* Every Rockbox codec already reports its actual post-seek position via ci->set_elapsed(). */
}

void rb_player_set_elapsed(unsigned long ms) {
    if (!g_seek_pending) {
        g_elapsed_ms = (uint32_t)ms;
    }
}

static int run_selected_codec(RbCodecId id) {
    int mrc = -99, rrc = -99;
    switch (id) {
    case RB_CODEC_WAV:
        if ((mrc = rb_wav_codec_main(RB_CODEC_LOAD)) == 0) rrc = rb_wav_codec_run();
        rb_wav_codec_main(RB_CODEC_UNLOAD);
        break;
    case RB_CODEC_AIFF:
        if ((mrc = rb_aiff_codec_main(RB_CODEC_LOAD)) == 0) rrc = rb_aiff_codec_run();
        rb_aiff_codec_main(RB_CODEC_UNLOAD);
        break;
    case RB_CODEC_FLAC:
        if ((mrc = rb_flac_codec_main(RB_CODEC_LOAD)) == 0) rrc = rb_flac_codec_run();
        rb_flac_codec_main(RB_CODEC_UNLOAD);
        break;
    case RB_CODEC_VORBIS:
        if ((mrc = rb_vorbis_codec_main(RB_CODEC_LOAD)) == 0) rrc = rb_vorbis_codec_run();
        rb_vorbis_codec_main(RB_CODEC_UNLOAD);
        break;
    case RB_CODEC_OPUS:
        if ((mrc = rb_opus_codec_main(RB_CODEC_LOAD)) == 0) rrc = rb_opus_codec_run();
        rb_opus_codec_main(RB_CODEC_UNLOAD);
        break;
    case RB_CODEC_AAC_M4A:
        if ((mrc = rb_aac_codec_main(RB_CODEC_LOAD)) == 0) rrc = rb_aac_codec_run();
        rb_aac_codec_main(RB_CODEC_UNLOAD);
        break;
    case RB_CODEC_AAC_RAW:
        if ((mrc = rb_aac_bsf_codec_main(RB_CODEC_LOAD)) == 0) rrc = rb_aac_bsf_codec_run();
        rb_aac_bsf_codec_main(RB_CODEC_UNLOAD);
        break;
    case RB_CODEC_ALAC:
        if ((mrc = rb_alac_codec_main(RB_CODEC_LOAD)) == 0) rrc = rb_alac_codec_run();
        rb_alac_codec_main(RB_CODEC_UNLOAD);
        break;
    case RB_CODEC_WAVPACK:
        if ((mrc = rb_wavpack_codec_main(RB_CODEC_LOAD)) == 0) rrc = rb_wavpack_codec_run();
        rb_wavpack_codec_main(RB_CODEC_UNLOAD);
        break;
    case RB_CODEC_MPA:
        if ((mrc = rb_mpa_codec_main(RB_CODEC_LOAD)) == 0) rrc = rb_mpa_codec_run();
        rb_mpa_codec_main(RB_CODEC_UNLOAD);
        break;
    default:
        break;
    }
    if (mrc != 0 || rrc != 0) {
        static char cmsg[96];
        update_snprintf(cmsg, sizeof(cmsg), "rb_codec id=%d mrc=%d rrc=%d chunks=%u\r\n",
                        (int)id, mrc, rrc, (unsigned)g_chunks_pushed);
        update_log_printf(cmsg);
    }
    return rrc;
}

/* Dedicated T-Kernel worker task entry (32 KiB stack, never touches USRAPP stack) */
static void rb_worker_task_entry(int stacd, void *exinf) {
    (void)stacd;
    (void)exinf;

    for (;;) {
        uint32_t ptn = 0;
        tk_set_flg(g_worker_flg, RB_FLG_IDLE);
        tk_wai_flg(g_worker_flg, RB_FLG_START, TWF_ANDW | TWF_CLR, &ptn, -1);
        tk_clr_flg(g_worker_flg, ~RB_FLG_IDLE);

        if (!g_stop_req && g_stream_hdl && g_file_fp) {
            run_selected_codec(g_meta.codec_id);

            if (!g_stop_req) {
                /* Send tiny silence tail with eos_flag=1 and wait for AudCtrl EOS */
                RbRingSlot *eos = acquire_slot(0);
                if (eos && g_stream_hdl) {
                    dm5_memset(eos->pcm, 0, 64u * 4u);
                    dm5_memset(&eos->pkt, 0, sizeof(eos->pkt));
                    eos->pkt.pcm_ptr  = eos->pcm;
                    eos->pkt.byte_len = 64u * 4u;
                    eos->pkt.eos_flag = 1u;
                    eos->in_use       = 1u;
                    if (AudCtrlPushPcmBuffer(g_stream_hdl, &eos->pkt) == 0) {
                        for (int w = 0; w < 200 && !g_stop_req; w++) {
                            void *msg = NULL;
                            if (tk_rcv_mbx(g_stream_mbx, &msg, 20) == 0 && msg != NULL) {
                                uint16_t code = *(uint16_t *)((uint8_t *)msg + 6);
                                AudCtrlRelNotifyMsg(g_stream_hdl, msg);
                                if (code == 0x102u) break;
                            }
                        }
                    } else {
                        eos->in_use = 0u;
                    }
                }
                g_eof_reached = 1;
            }
        }
    }
}

static int ensure_worker_created(void) {
    if (g_stream_mbx <= 0) {
        RbTkCmbx cmbx;
        cmbx.exinf = NULL;
        cmbx.mbxatr = 0;
        int mid = tk_cre_mbx(&cmbx);
        if (mid <= 0) return -1;
        g_stream_mbx = mid;
    }
    if (g_worker_flg <= 0) {
        TkCflg cflg;
        cflg.exinf = NULL;
        cflg.flgatr = 0;
        cflg.iflgptn = RB_FLG_IDLE | RB_FLG_RESUMED;
        int fid = tk_cre_flg(&cflg);
        if (fid <= 0) return -2;
        g_worker_flg = fid;
    }
    if (g_worker_tsk <= 0) {
        TkCtsk ctsk;
        dm5_memset(&ctsk, 0, sizeof(ctsk));
        ctsk.exinf   = NULL;
        ctsk.tskatr  = 0x1041u;
        ctsk.task    = (void *)rb_worker_task_entry;
        ctsk.itskpri = 24;
        ctsk.stksz   = (int32_t)RB_WORKER_STACK_BYTES;
        dm5_memcpy(ctsk.dsname, "RBPLAY  ", 8);
        int tid = tk_cre_tsk(&ctsk);
        if (tid <= 0) return -3;
        if (tk_sta_tsk(tid, 0) != 0) {
            tk_del_tsk(tid);
            return -4;
        }
        g_worker_tsk = tid;
    }
    return 0;
}

static void set_codec_clock(uint32_t target_sr) {
    int mode = (target_sr == 48000u) ? 0 : 1;
    fw_codec_clk_lock(1);
    if (*DM5_CODEC_SR_CACHE_ADDR != (uint16_t)target_sr) {
        *DM5_CODEC_SR_CACHE_ADDR = (uint16_t)target_sr;
        AudCtrlSetCodecClock(mode, target_sr);
    }
    fw_codec_clk_lock(0);
    g_hw_sr = target_sr;
}

int rb_player_start_at(const uint16_t *utf16_path, AudioFmt hint_fmt, uint32_t start_pos_ms) {
    if (!utf16_path || utf16_path[0] == 0) return -1;
    if (g_active || g_stream_hdl) {
        rb_player_stop();
    }

    if (ensure_worker_created() != 0) return -2;

    /* 1. Probe container & audio parameters */
    if (rb_probe_track(utf16_path, hint_fmt, &g_meta) != 0 || g_meta.codec_id == RB_CODEC_NONE) {
        update_log_printf("rb_start fail: probe rc=-3\r\n");
        return -3;
    }

    if (start_pos_ms > 0u && g_meta.length_ms > 0u && start_pos_ms >= g_meta.length_ms) {
        start_pos_ms = (g_meta.length_ms > 500u) ? (g_meta.length_ms - 500u) : 0u;
    }

    /* 2. Allocate read cache & codec scratch pool from 26 MiB cached OS heap */
    g_file_buf  = (uint8_t *)firmware_malloc(RB_FILE_BUF_BYTES);
    g_codec_mem = (uint8_t *)firmware_malloc(RB_CODEC_MEM_BYTES);
    if (!g_file_buf || !g_codec_mem) {
        update_log_printf("rb_start fail: malloc rc=-4\r\n");
        rb_player_stop();
        return -4;
    }

    /* 3. Open file */
    dm5_utf16_copy(g_open_path_w, FMODE_MAX_PATH, utf16_path);
    dm5_path_slashes_to_backslashes(g_open_path_w);
    static const uint16_t mode_rb[] = { 'r', 'b', 0 };
    g_file_fp = firmware_wfopen(g_open_path_w, mode_rb);
    if (!g_file_fp) {
        update_log_printf("rb_start fail: fopen rc=-5\r\n");
        rb_player_stop();
        return -5;
    }

    /* 4. Silence TTS & acquire system controller playback lock */
    fmode_tts_stop();
    drain_stream_mbx();
    uint32_t flgptn = 0;
    fw_syscnt_notify(1, 0x20000u);
    int flgid = *DM5_SYSCNT_FLG_ID_ADDR;
    if (flgid > 0) {
        tk_wai_flg(flgid, 1u, 0x11u, &flgptn, 3000);
    }
    g_syscnt_locked = 1;

    /* Ensure TTS warm idle AUDDEV handle (if any) has finished closing after SYSCNT bit 0x02 */
    for (int w = 0; w < 20 && *(void *volatile *)0x30df8100 != NULL; w++) {
        tk_dly_tsk(10);
    }

    /* 5. Match hardware clock domain (48 kHz for 48k/96k/24k/16k/32k; 44.1 kHz otherwise) */
    uint32_t target_sr = rb_choose_hw_rate(g_meta.frequency);
    set_codec_clock(target_sr);

    /* 6. Program Wolfson DAC hardware volume & open AudCtrlRenderStream at unity (30 = 0 dB)
     *    digital gain so full 16-bit dynamic range reaches the DAC (mirrors TextReader in tts_stream.c).
     */
    RbStreamOpts sopts;
    dm5_memset(&sopts, 0, sizeof(sopts));
    int vol = fw_play_opt_get1();
    if (vol < 0) vol = 0;
    if (vol > 30) vol = 30;
    fw_codec_set_dac_vol((uint32_t)vol, fw_get_headphone_flag());
    int spd = fw_play_opt_speed();
    if (spd < 50 || spd > 200) spd = 100;
    sopts.volume = (vol == 0) ? 0u : 30u;
    sopts.speed  = (uint16_t)((spd <= 100) ? spd : 100);
    sopts.flags  = (spd != 100) ? 1u : 0u;

    void *hdl = NULL;
    int rc = AudCtrlRenderStream(g_stream_mbx, &sopts, &hdl);
    if (rc != 0 || hdl == NULL) {
        static char err_msg[64];
        update_snprintf(err_msg, sizeof(err_msg), "rb_start fail: RenderStream rc=%d\r\n", rc);
        update_log_printf(err_msg);
        rb_player_stop();
        return -6;
    }
    g_stream_hdl = hdl;

    /* Attach our upstream completion callback on head component (AUDSOD or AUDDEV) */
    uint8_t *h = (uint8_t *)hdl;
    void *head = *(void **)(h + 0x10);
    if (!head) head = *(void **)(h + 0x28);
    if (head) {
        void **vt = *(void ***)head;
        typedef int (*SetUpstreamFn)(void *comp, void *upstream);
        SetUpstreamFn set_up = (SetUpstreamFn)vt[0x0C / 4];
        if (set_up) {
            set_up(head, &g_rb_upstream_obj);
        }
    }

    if (AudCtrlRun(g_stream_hdl) != 0) {
        update_log_printf("rb_start fail: AudCtrlRun rc=-7\r\n");
        rb_player_stop();
        return -7;
    }
    if (spd > 100 && spd <= 200) {
        AudCtrlSetSpeed(g_stream_hdl, spd);
    }

    /* 7. Init DSP + shim and wake worker task */
    reset_ring();
    rb_dsp_init(&g_dsp, g_meta.frequency ? g_meta.frequency : target_sr,
                target_sr, emit_stereo_s16_cb, NULL);
    rb_shim_bind(g_file_fp, &g_meta, g_file_buf, RB_FILE_BUF_BYTES,
                 g_codec_mem, RB_CODEC_MEM_BYTES, start_pos_ms);

    g_stop_req = 0;
    g_paused = 0;
    g_eof_reached = 0;
    g_seek_pending = 0;
    g_seek_mode = 0;
    g_seek_target_ms = start_pos_ms;
    g_elapsed_ms = start_pos_ms;
    g_chunks_pushed = 0;
    g_active = 1;

    tk_clr_flg(g_worker_flg, ~(RB_FLG_STOP | RB_FLG_IDLE | RB_FLG_SEEK));
    tk_set_flg(g_worker_flg, RB_FLG_START | RB_FLG_RESUMED);

    dm5_set_led(DM5_LED_PLAY_PIN, 1);
    return 0;
}

int rb_player_start(const uint16_t *utf16_path, AudioFmt hint_fmt) {
    return rb_player_start_at(utf16_path, hint_fmt, 0u);
}

int rb_player_toggle_pause(void) {
    if (!g_active || !g_stream_hdl) return -1;
    if (g_paused) {
        fmode_tts_stop();
        if (AudCtrlRun(g_stream_hdl) == 0) {
            g_paused = 0;
            tk_set_flg(g_worker_flg, RB_FLG_RESUMED);
            dm5_set_led(DM5_LED_PLAY_PIN, 1);
        }
    } else {
        g_paused = 1;
        tk_clr_flg(g_worker_flg, ~RB_FLG_RESUMED);
        if (AudCtrlPause(g_stream_hdl) == 0) {
            dm5_set_led(DM5_LED_PLAY_PIN, 0);
        }
    }
    return 0;
}

int rb_player_restart(void) {
    return rb_player_seek_to_ms(0u);
}

int rb_player_seek_to_ms(uint32_t target_ms) {
    if (!g_active) return -1;
    if (g_meta.length_ms > 0u && target_ms >= g_meta.length_ms) {
        target_ms = (g_meta.length_ms > 500u) ? (g_meta.length_ms - 500u) : 0u;
    }
    g_seek_target_ms = target_ms;
    g_elapsed_ms = target_ms;
    g_seek_pending = 1;
    if (g_worker_flg > 0) {
        tk_set_flg(g_worker_flg, RB_FLG_SEEK);
    }
    return 0;
}

int rb_player_seek_delta_ms(int delta_ms) {
    if (!g_active) return -1;
    int64_t tgt = (int64_t)g_elapsed_ms + (int64_t)delta_ms;
    if (tgt < 0) tgt = 0;
    return rb_player_seek_to_ms((uint32_t)tgt);
}

uint32_t rb_player_duration_ms(void) {
    return g_meta.length_ms;
}

void rb_player_set_seek_mode(int active) {
    g_seek_mode = active ? 1 : 0;
}

void rb_player_set_volume(int vol) {
    if (vol < 0) vol = 0;
    if (vol > 30) vol = 30;
    fw_codec_set_dac_vol((uint32_t)vol, fw_get_headphone_flag());
    if (g_stream_hdl) {
        AudCtrlSetVolume(g_stream_hdl, (vol == 0) ? 0u : 30u);
    }
}

int rb_player_stop(void) {
    g_stop_req = 1;
    g_paused = 0;
    g_seek_pending = 0;
    g_seek_mode = 0;

    if (g_worker_flg > 0) {
        tk_set_flg(g_worker_flg, RB_FLG_STOP | RB_FLG_RESUMED | RB_FLG_SEEK);
    }

    /* Stop AudCtrl first so any blocked ring-slot acquisition unblocks immediately */
    if (g_stream_hdl) {
        AudCtrlStop(g_stream_hdl);
    }

    /* Wait for worker task to finish codec_run() and return to IDLE */
    if (g_worker_flg > 0 && g_worker_tsk > 0) {
        uint32_t ptn = 0;
        tk_wai_flg(g_worker_flg, RB_FLG_IDLE, TWF_ANDW, &ptn, 2000);
    }

    if (g_stream_hdl) {
        drain_stream_mbx();
        AudCtrlCloseHandle(g_stream_hdl);
        g_stream_hdl = NULL;
    }

    rb_shim_unbind();

    if (g_file_fp) {
        firmware_fclose(g_file_fp);
        g_file_fp = NULL;
    }
    if (g_file_buf) {
        firmware_free(g_file_buf);
        g_file_buf = NULL;
    }
    if (g_codec_mem) {
        firmware_free(g_codec_mem);
        g_codec_mem = NULL;
    }

    reset_ring();
    g_active = 0;
    g_eof_reached = 0;
    g_elapsed_ms = 0;
    dm5_set_led(DM5_LED_PLAY_PIN, 0);

    if (g_syscnt_locked) {
        /* Restore 44.1 kHz baseline clock before releasing system controller */
        set_codec_clock(44100u);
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

int rb_player_is_active(void) {
    return g_active;
}

int rb_player_is_paused(void) {
    return g_active && g_paused;
}

void rb_player_poll_tick(void) {
    if (!g_active) return;
    if (g_eof_reached) {
        rb_player_stop();
    }
}

uint64_t rb_player_pos_ms(void) {
    return (uint64_t)g_elapsed_ms;
}

uint32_t rb_player_elapsed_sec(void) {
    return g_elapsed_ms / 1000u;
}

void rb_player_format_info(char *out, size_t out_sz) {
    update_snprintf(
        out, out_sz,
        "playinfo: backend=rockbox codec=%s sr=%u hw_sr=%u ch=%u bps=%u pos_ms=%u dur_ms=%u chunks=%u active=%d paused=%d",
        rb_codec_name(g_meta.codec_id),
        (unsigned)g_meta.frequency,
        (unsigned)g_hw_sr,
        (unsigned)g_meta.channels,
        (unsigned)g_meta.bits_per_sample,
        (unsigned)g_elapsed_ms,
        (unsigned)g_meta.length_ms,
        (unsigned)g_chunks_pushed,
        g_active,
        g_paused);
}

void rb_player_format_speech(char *out, size_t out_sz) {
    unsigned khz_whole = g_meta.frequency / 1000u;
    unsigned khz_tenth = (g_meta.frequency % 1000u) / 100u;
    if (khz_tenth) {
        update_snprintf(out, out_sz, "%s, %u point %u kilohertz, Rockbox",
                        rb_codec_name(g_meta.codec_id), khz_whole, khz_tenth);
    } else {
        update_snprintf(out, out_sz, "%s, %u kilohertz, Rockbox",
                        rb_codec_name(g_meta.codec_id), khz_whole);
    }
}
