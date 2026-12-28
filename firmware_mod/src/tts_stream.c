#include "folder_mode.h"

/* Verified TTSCNT / AudCtrl globals (from FUN_3015a23a, FUN_3015b69a, FUN_3015b6fc, FUN_3015b7cc) */
#define DM5_TTS_IN_MBX_ADDR       ((volatile int *)0x30da8f28)   /* TTSCNT main input mbx */
#define DM5_TTS_BROKER_MBX_ADDR   ((volatile int *)0x30da8f34)   /* Broker input mbx */
#define DM5_TTS_AUDCTRL_MBX_ADDR  ((volatile int *)0x30da8f38)   /* AudCtrl EOS notify mbx */
#define DM5_TTS_BROKER_TSK_ADDR   ((volatile int *)0x30da8d24)   /* Broker task ID */
#define DM5_TTS_ACTIVE_HDL_SLOT   ((void *volatile *)0x30df8100) /* *(0x30df80f8 + 8) */
#define DM5_CODEC_SR_CACHE_ADDR   ((volatile uint16_t *)0x30dab772)

/* Streaming PCM configuration:
 * Vocalizer outputs 16,000 Hz 16-bit signed mono PCM.
 * Request 1,200 bytes (600 samples = 37.5 ms) per callback so the VERY FIRST chunk
 * upsampled to 44.1 kHz stereo (~1,654 frames = 6,616 B) immediately fills AUDSOD's
 * 0x1800-byte (6,144 B) DMA block and starts playing out the speaker right away!
 */
#define TTS_VOC_CHUNK_BYTES       1200u
#define TTS_RING_SLOTS            8u
#define TTS_SLOT_MAX_FRAMES       2048u /* 2048 stereo frames = 4096 int16_t = 8192 B */

typedef struct {
    void    *mbx_next;   /* +0x00: T-Kernel mailbox queue link */
    uint16_t pad4;       /* +0x04 */
    uint16_t msg_type;   /* +0x06: set to 5 by AudCtrlPushPcmBuffer */
    uint16_t pad8;       /* +0x08 */
    uint16_t pad10;      /* +0x0A */
    void    *pcm_ptr;    /* +0x0C: 16-bit stereo PCM buffer */
    uint32_t byte_len;   /* +0x10: byte length (multiple of 4) */
    uint32_t eos_flag;   /* +0x14: 0 = streaming chunk, 1 = end-of-stream */
    uint32_t zero;       /* +0x18: 0 */
} AudCtrlPcmPkt;

_Static_assert(sizeof(AudCtrlPcmPkt) == 0x1C, "AudCtrlPcmPkt size mismatch");
_Static_assert(offsetof(AudCtrlPcmPkt, pcm_ptr) == 0x0C, "AudCtrlPcmPkt.pcm_ptr offset mismatch");
_Static_assert(offsetof(AudCtrlPcmPkt, eos_flag) == 0x14, "AudCtrlPcmPkt.eos_flag offset mismatch");

typedef struct {
    AudCtrlPcmPkt pkt;
    volatile uint32_t in_use;
    int16_t pcm[TTS_SLOT_MAX_FRAMES * 2];
} TtsRingSlot;

typedef struct {
    uint32_t flags;      /* +0x00: bit 0 = enable AUDSOD speed control */
    uint32_t out_flags;  /* +0x04: written by AudCtrlRenderStream */
    uint16_t volume;     /* +0x08: 0..30 */
    uint16_t speed;      /* +0x0A: playback speed % */
    uint32_t reserved[5];/* +0x0C..+0x1F */
} AudCtrlStreamOpts;

_Static_assert(sizeof(AudCtrlStreamOpts) == 0x20, "AudCtrlStreamOpts size mismatch");

/* T-Kernel ref structs (matching FUN_3015b69a & FUN_3015a34e layouts) */
typedef struct {
    void *exinf;
    int   wtsk;
    void *pk_msg;
} TkRmbx;

_Static_assert(offsetof(TkRmbx, pk_msg) == 0x08, "TkRmbx.pk_msg offset mismatch");

typedef struct {
    void *exinf;
    int   tskpri;
    int   tskbpri;
    uint32_t tskstat;
    uint32_t tskwait;
    uint32_t extra[8];
} TkRtsk;

_Static_assert(offsetof(TkRtsk, tskstat) == 0x0C, "TkRtsk.tskstat offset mismatch");
_Static_assert(offsetof(TkRtsk, tskwait) == 0x10, "TkRtsk.tskwait offset mismatch");

/* Static streaming buffers in overlay .bss (zero heap churn, zero stack pressure!) */
static uint8_t     g_voc_chunk_buf[TTS_VOC_CHUNK_BYTES + 16];
static TtsRingSlot g_ring[TTS_RING_SLOTS];
static uint32_t    g_ring_head = 0;

/* Per-utterance streaming resampler & control state */
static uint32_t g_out_sr = 44100u;
static uint32_t g_step_q16 = 23779u; /* (16000 << 16) / 44100 */
static uint32_t g_phase_q16 = 0;
static int16_t  g_prev_sample = 0;
static int      g_has_prev = 0;
static int      g_chunks_pushed = 0;
static int      g_eos_sent = 0;
static int      g_aborted = 0;

/* Per-utterance timing telemetry (ms via tk_get_otm) */
static uint32_t g_t_enq = 0;
static uint32_t g_t_prep = 0;
static uint32_t g_t_open_done = 0;
static uint32_t g_t_first_chunk = 0;
static uint32_t g_t_voc_done = 0;
static uint32_t g_t_eos = 0;
static uint32_t g_last_chunks = 0;
static int      g_last_aborted = 0;

static uint32_t now_ms(void) {
    uint32_t t[2] = { 0, 0 };
    tk_get_otm(t);
    return t[1];
}

void fmode_tts_mark_enqueue(void) {
    g_t_enq = now_ms();
}

void fmode_tts_format_stats(char *out, size_t out_sz) {
    uint32_t d_broker = g_t_prep - g_t_enq;
    uint32_t d_open   = g_t_open_done - g_t_prep;
    uint32_t d_first  = g_t_first_chunk - g_t_open_done;
    uint32_t d_voc    = g_t_voc_done - g_t_open_done;
    uint32_t d_eos    = g_t_eos - g_t_open_done;
    update_snprintf(
        out, out_sz,
        "ttsstats: broker=%ums open=%ums first_chunk=%ums voc_done=%ums eos=%ums chunks=%u abort=%d sr=%u",
        (unsigned)d_broker, (unsigned)d_open, (unsigned)d_first,
        (unsigned)d_voc, (unsigned)d_eos, (unsigned)g_last_chunks,
        g_last_aborted, (unsigned)g_out_sr);
}

/* Upstream completion callback object registered on AUDSOD / AUDDEV (vtable +0x28).
 * AUDSOD (FUN_300668fa) and AUDDEV (FUN_3004ac86/ad38) invoke vtable[0x28/4](self, pkt, status)
 * as soon as each AudCtrlPcmPkt is copied out (status=1) or flushed on stop (status=2),
 * and AUDSOD only clears its internal iStack_1c cursor when this upstream object is non-NULL!
 */
static int tts_upstream_on_pkt_done(void *self, AudCtrlPcmPkt *pkt, int status) {
    (void)self;
    (void)status;
    if (pkt) {
        for (uint32_t i = 0; i < TTS_RING_SLOTS; i++) {
            if (&g_ring[i].pkt == pkt) {
                g_ring[i].in_use = 0;
                break;
            }
        }
    }
    return 0;
}

static void * const g_tts_upstream_vtable[12] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    (void *)tts_upstream_on_pkt_done, /* +0x28 */
    0
};

typedef struct {
    void * const *vtable;
} TtsUpstreamObj;

static TtsUpstreamObj g_tts_upstream_obj = { g_tts_upstream_vtable };

static int mbx_has_pending(int mbx_id) {
    if (mbx_id <= 0) return 0;
    TkRmbx r;
    r.pk_msg = NULL;
    if (tk_ref_mbx(mbx_id, &r) == 0 && r.pk_msg != NULL) {
        return 1;
    }
    return 0;
}

static int tts_should_abort(const uint8_t *tts_ctx) {
    if (*(const volatile uint16_t *)(tts_ctx + 0x2c) != 0) {
        return 1;
    }
    if (mbx_has_pending(*DM5_TTS_IN_MBX_ADDR)) {
        return 1;
    }
    if (mbx_has_pending(*DM5_TTS_BROKER_MBX_ADDR)) {
        return 1;
    }
    return 0;
}

static void reset_ring_slots(void) {
    for (uint32_t i = 0; i < TTS_RING_SLOTS; i++) {
        g_ring[i].in_use = 0;
    }
    g_ring_head = 0;
}

/* Acquires the next free ring slot, waiting briefly if AudCtrl is backpressured.
 * Returns NULL immediately if the utterance is cancelled/superseded.
 */
static TtsRingSlot *acquire_ring_slot(const uint8_t *tts_ctx) {
    for (int waits = 0; waits < 400; waits++) {
        TtsRingSlot *slot = &g_ring[g_ring_head];
        if (!slot->in_use) {
            g_ring_head = (g_ring_head + 1u) % TTS_RING_SLOTS;
            return slot;
        }
        if (tts_should_abort(tts_ctx)) {
            return NULL;
        }
        tk_dly_tsk(5);
    }
    return NULL;
}

static int push_slot_to_audctrl(uint8_t *tts_ctx, TtsRingSlot *slot, uint32_t frames, uint32_t eos_flag) {
    void *handle = *(void **)(tts_ctx + 0x34);
    if (!handle) {
        return -1;
    }
    dm5_memset(&slot->pkt, 0, sizeof(slot->pkt));
    slot->pkt.pcm_ptr = slot->pcm;
    slot->pkt.byte_len = frames * 4u;
    slot->pkt.eos_flag = eos_flag;
    slot->pkt.zero = 0;
    slot->in_use = 1;

    int rc = AudCtrlPushPcmBuffer(handle, &slot->pkt);
    if (rc != 0) {
        slot->in_use = 0;
        return rc;
    }
    if (g_chunks_pushed == 0) {
        g_t_first_chunk = now_ms();
    }
    g_chunks_pushed++;
    g_last_chunks = (uint32_t)g_chunks_pushed;
    return 0;
}

/* ---- Hook 6: Replaces FUN_3015a23a(tts_ctx) (stop & close AudCtrl handle) ---- */
__attribute__((used))
int hook_tts_stop_audctrl(uint8_t *tts_ctx) {
    int rc = 0;
    void *handle = *(void **)(tts_ctx + 0x34);
    if (handle != NULL) {
        fw_audio_stop_notify();
        for (int i = 0; i < 50 && fw_tts_wait_busy_flag() != 0; i++) {
            tk_dly_tsk(10);
        }
        AudCtrlStop(handle);
        /* Drain any stale EOS/notification packets left on AudCtrl mailbox before closing */
        int mbx = *DM5_TTS_AUDCTRL_MBX_ADDR;
        if (mbx > 0) {
            void *stale = NULL;
            while (tk_rcv_mbx(mbx, &stale, 0) == 0 && stale != NULL) {
                AudCtrlRelNotifyMsg(handle, stale);
            }
        }
        *DM5_TTS_ACTIVE_HDL_SLOT = NULL;
        rc = AudCtrlCloseHandle(handle);
        *(void **)(tts_ctx + 0x34) = NULL;
        reset_ring_slots();
    }
    return rc;
}

/* Opens AudCtrlRenderStream (mirroring FUN_3015b7cc), attaches our upstream callback
 * BEFORE AudCtrlRun so multi-chunk streaming & completion callbacks work cleanly.
 */
static int tts_open_audctrl(uint8_t *tts_ctx) {
    AudCtrlStreamOpts opts;
    dm5_memset(&opts, 0, sizeof(opts));

    int16_t mode = *(int16_t *)(tts_ctx + 0x2e);
    if (mode == 8) {
        /* TextReader mode */
        int hp = fw_get_headphone_flag();
        int vol = fw_play_opt_get1();
        fw_codec_set_dac_vol((uint32_t)vol, hp);
        opts.volume = 30u;
        opts.speed = (uint16_t)fw_play_opt_speed();
    } else {
        fw_tts_route_audio();
        opts.volume = (uint16_t)fw_tts_get_volume();
        opts.speed = (uint16_t)fw_tts_get_speed();
    }

    if (fw_play_opt_get1() == 0) {
        fw_codec_clk_lock(1);
        fw_codec_set_dac_vol(0u, fw_get_headphone_flag());
        fw_codec_clk_lock(0);
    }

    if ((fw_get_audio_status() & 2u) == 0) {
        opts.flags = 1u; /* Enable AUDSOD speed control */
    }

    void *handle = NULL;
    int rc = AudCtrlRenderStream(*DM5_TTS_AUDCTRL_MBX_ADDR, &opts, &handle);
    *(void **)(tts_ctx + 0x34) = handle;
    *DM5_TTS_ACTIVE_HDL_SLOT = handle;
    if (rc != 0 || handle == NULL) {
        return (rc != 0) ? rc : -1;
    }

    /* Register our upstream completion callback on the head component (AUDSOD or AUDDEV)
     * BEFORE AudCtrlRun() transitions it out of state 1 (Loaded).
     */
    uint8_t *h = (uint8_t *)handle;
    void *head = *(void **)(h + 0x10); /* AUDSOD */
    if (!head) {
        head = *(void **)(h + 0x28);   /* AUDDEV */
    }
    if (head) {
        void **vt = *(void ***)head;
        typedef int (*SetUpstreamFn)(void *comp, void *upstream);
        SetUpstreamFn set_up = (SetUpstreamFn)vt[0x0C / 4];
        if (set_up) {
            set_up(head, &g_tts_upstream_obj);
        }
    }

    g_out_sr = (*DM5_CODEC_SR_CACHE_ADDR == 48000u) ? 48000u : 44100u;
    g_step_q16 = (g_out_sr == 48000u) ? 21845u : 23779u; /* (16000 << 16) / out_sr */

    rc = AudCtrlRun(handle);
    if (rc != 0) {
        hook_tts_stop_audctrl(tts_ctx);
        return rc;
    }
    return 0;
}

/* ---- Hook 2: Replaces FUN_3015b870(tts_ctx) (prepare before Vocalizer speak) ---- */
__attribute__((used))
int hook_tts_prepare(uint8_t *tts_ctx) {
    g_t_prep = now_ms();
    hook_tts_stop_audctrl(tts_ctx);
    reset_ring_slots();

    g_phase_q16 = 0;
    g_prev_sample = 0;
    g_has_prev = 0;
    g_chunks_pushed = 0;
    g_eos_sent = 0;
    g_aborted = 0;
    g_last_aborted = 0;
    g_last_chunks = 0;

    int rc = tts_open_audctrl(tts_ctx);
    g_t_open_done = now_ms();
    g_t_first_chunk = g_t_open_done;
    g_t_voc_done = g_t_open_done;
    g_t_eos = g_t_open_done;
    return rc;
}

/* ---- Hook 3: Replaces FUN_3015a34e (Nuance Vocalizer streaming output callback) ---- */
__attribute__((used))
uint32_t hook_tts_vocalizer_cb(void *inst1, uint32_t inst2, uint8_t *tts_ctx, uint16_t *ev) {
    (void)inst1;
    (void)inst2;
    if (!ev || !tts_ctx) return 0;

    uint16_t ev_type = ev[0];

    if (ev_type == 1) {
        /* Start of utterance */
        if (tts_should_abort(tts_ctx)) {
            g_aborted = 1;
            return 1;
        }
        return 0;
    }

    if (ev_type == 8) {
        /* Request PCM output buffer for next synthesis slice */
        if (tts_should_abort(tts_ctx)) {
            g_aborted = 1;
            return 1;
        }
        uint32_t *req = *(uint32_t **)(ev + 4);
        req[2] = (uint32_t)g_voc_chunk_buf;       /* +0x08: PCM buffer ptr */
        req[1] = TTS_VOC_CHUNK_BYTES;             /* +0x04: 1200 B = 600 samples = 37.5 ms */
        req[4] = *(uint32_t *)(tts_ctx + 0xa4);   /* +0x10: marker buffer */
        req[3] = 0x32u;                           /* +0x0C: max markers */
        return 0;
    }

    if (ev_type == 0x10) {
        /* Synthesized 16 kHz mono PCM chunk ready -> upsample & push to AudCtrl immediately! */
        if (tts_should_abort(tts_ctx)) {
            g_aborted = 1;
            return 1;
        }
        uint32_t *out = *(uint32_t **)(ev + 4);
        const int16_t *in_mono = (const int16_t *)out[2];
        uint32_t in_bytes = out[1];
        uint32_t in_samples = in_bytes >> 1;
        if (!in_mono || in_samples == 0) {
            return 0;
        }

        TtsRingSlot *slot = acquire_ring_slot(tts_ctx);
        if (!slot) {
            g_aborted = 1;
            return 1;
        }

        int16_t *dst = slot->pcm;
        uint32_t out_frames = 0;

        if (!g_has_prev) {
            g_prev_sample = in_mono[0];
            g_has_prev = 1;
            g_phase_q16 = 0;
        }

        /* Seamless linear interpolation: 16,000 Hz mono -> 44,100/48,000 Hz stereo.
         * Phase index 0 interpolates between g_prev_sample and in_mono[0];
         * phase index i >= 1 interpolates between in_mono[i-1] and in_mono[i].
         */
        uint32_t limit_q16 = in_samples << 16;
        uint32_t phase = g_phase_q16;
        uint32_t step = g_step_q16;

        while (phase < limit_q16 && out_frames < TTS_SLOT_MAX_FRAMES) {
            uint32_t idx = phase >> 16;
            int32_t frac = (int32_t)(phase & 0xFFFFu);
            int32_t s0 = (idx == 0) ? (int32_t)g_prev_sample : (int32_t)in_mono[idx - 1u];
            int32_t s1 = (int32_t)in_mono[idx];
            int16_t sample = (int16_t)(s0 + (((s1 - s0) * frac) >> 16));
            dst[out_frames * 2u] = sample;
            dst[out_frames * 2u + 1u] = sample;
            out_frames++;
            phase += step;
        }

        g_phase_q16 = phase - limit_q16;
        g_prev_sample = in_mono[in_samples - 1u];

        if (out_frames > 0) {
            if (push_slot_to_audctrl(tts_ctx, slot, out_frames, 0u) != 0) {
                g_aborted = 1;
                return 1;
            }
        }
        return 0;
    }

    if (ev_type == 2) {
        g_t_voc_done = now_ms();
        /* End of utterance -> push tiny EOS flush packet so AudCtrl finishes cleanly */
        if (tts_should_abort(tts_ctx) || g_aborted) {
            g_aborted = 1;
            return 0;
        }
        if (g_chunks_pushed > 0) {
            TtsRingSlot *slot = acquire_ring_slot(tts_ctx);
            if (slot) {
                /* 64 zero stereo frames (~1.5 ms silence tail) with eos_flag=1 */
                dm5_memset(slot->pcm, 0, 64u * 4u);
                if (push_slot_to_audctrl(tts_ctx, slot, 64u, 1u) == 0) {
                    g_eos_sent = 1;
                }
            }
        }
        return 0;
    }

    return 0;
}

/* ---- Hook 4: Replaces FUN_3015b6fc(tts_ctx) (wait for AudCtrl EOS or fast 20ms cancel) ---- */
__attribute__((used))
uint32_t hook_tts_wait_eos(uint8_t *tts_ctx) {
    if (g_aborted || !g_eos_sent) {
        g_last_aborted = g_aborted;
        g_t_eos = now_ms();
        *(uint16_t *)(tts_ctx + 0x2c) = 0;
        return g_aborted ? 5u : 0u;
    }

    void *handle = *(void **)(tts_ctx + 0x34);
    int mbx = *DM5_TTS_AUDCTRL_MBX_ADDR;
    if (!handle || mbx <= 0) {
        return 0u;
    }

    void *msg = NULL;
    for (int ticks = 0; ticks < 1500; ticks++) {
        /* 20 ms poll timeout (down from stock 600 ms!) for instant interruption */
        int rc = tk_rcv_mbx(mbx, &msg, 20);
        if (rc == 0 && msg != NULL) {
            uint16_t code = *(uint16_t *)((uint8_t *)msg + 6);
            AudCtrlRelNotifyMsg(handle, msg);
            if (code == 0x102u) {
                g_t_eos = now_ms();
                AudCtrlSetNotifyMbx(handle, 0);
                update_log_printf(" TTS_AC_END_OF_STREAM \r\n");
                return 0u;
            }
            ticks = 0;
            continue;
        }
        if (tts_should_abort(tts_ctx)) {
            g_last_aborted = 1;
            g_t_eos = now_ms();
            update_log_printf(" TTS_ERROR_CANCEL \r\n");
            *(uint16_t *)(tts_ctx + 0x2c) = 0;
            return 5u;
        }
    }
    g_t_eos = now_ms();
    return 6u;
}

/* ---- Hook 5: Replaces FUN_3015b69a(tts_ctx) (fast per-utterance teardown, no OpenMAX) ---- */
__attribute__((used))
int hook_tts_teardown(uint8_t *tts_ctx) {
    hook_tts_stop_audctrl(tts_ctx);

    /* Release SYSCNT TTS bit (0x10) when no further speech is queued (exact stock logic) */
    if (!mbx_has_pending(*DM5_TTS_IN_MBX_ADDR)) {
        TkRtsk rt;
        dm5_memset(&rt, 0, sizeof(rt));
        if (tk_ref_tsk(*DM5_TTS_BROKER_TSK_ADDR, &rt) == 0 &&
            rt.tskstat == 4u && rt.tskwait == 1u) {
            fw_tts_syscnt_release();
        }
    }
    return 0;
}
