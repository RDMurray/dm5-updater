#include "rb_player.h"

/* Output staging chunk for rb_dsp_process (512 stereo frames = 2048 B, static in .bss) */
#define RB_DSP_CHUNK_FRAMES 512u
static int16_t g_dsp_stage_buf[RB_DSP_CHUNK_FRAMES * 2u];

uint32_t rb_choose_hw_rate(uint32_t src_sr) {
    if (src_sr == 0u) return 44100u;
    /* 48 kHz family: 8, 12, 16, 24, 32, 48, 64, 96, 192 kHz -> 48,000 Hz clock */
    if ((src_sr % 8000u) == 0u || (src_sr % 12000u) == 0u) {
        return 48000u;
    }
    /* 44.1 kHz family: 11.025, 22.05, 44.1, 88.2, 176.4 kHz -> 44,100 Hz clock */
    return 44100u;
}

static inline int16_t clip_s16(int32_t x) {
    if (x > 32767) return 32767;
    if (x < -32768) return -32768;
    return (int16_t)x;
}

/* Scale normalized Q28 int32_t sample down to signed 16-bit with lightweight TPDF dither */
static inline int16_t q28_to_s16_dither(RbDspState *st, int32_t s_q28) {
    /* LCG producing uniform 13-bit noise in [0..8191], TPDF via difference with previous */
    st->dither_rng = st->dither_rng * 1664525u + 1013904223u;
    int32_t r = (int32_t)((st->dither_rng >> 19) & 0x1FFFu); /* 13 bits = Q28->Q15 shift */
    int32_t tpdf = r - st->dither_prev;
    st->dither_prev = r;
    int32_t v = (s_q28 + tpdf) >> 13;
    return clip_s16(v);
}

/* Normalize codec sample to internal Q28 signed int32_t */
static inline int32_t norm_to_q28(int32_t raw, int depth) {
    if (depth <= 16) {
        return raw << 13; /* int16_t (Q15) -> Q28 */
    }
    if (depth == 28) {
        return raw;
    }
    if (depth > 28) {
        return raw >> (depth - 28);
    }
    return raw << (28 - depth);
}

/* 4-point Catmull-Rom / cubic Hermite interpolation in Q16 fractional phase */
static inline int32_t hermite_q28(int32_t xm1, int32_t x0, int32_t x1, int32_t x2, uint32_t frac_q16) {
    /* Use 64-bit intermediates to avoid any overflow on full-scale Q28 samples */
    int64_t c0 = x0;
    int64_t c1 = ((int64_t)x1 - (int64_t)xm1) >> 1;
    int64_t c2 = (int64_t)xm1 - ((int64_t)x0 * 5 >> 1) + ((int64_t)x1 << 1) - ((int64_t)x2 >> 1);
    int64_t c3 = (((int64_t)x2 - (int64_t)xm1) >> 1) + (((int64_t)x0 - (int64_t)x1) * 3 >> 1);

    int64_t t = (int64_t)frac_q16;
    int64_t acc = ((c3 * t) >> 16) + c2;
    acc = ((acc * t) >> 16) + c1;
    acc = ((acc * t) >> 16) + c0;
    if (acc > 0x7FFFFFFFll) acc = 0x7FFFFFFFll;
    if (acc < -0x80000000ll) acc = -0x80000000ll;
    return (int32_t)acc;
}

static void update_step(RbDspState *st) {
    if (st->in_sr == 0u) st->in_sr = 44100u;
    if (st->out_sr == 0u) st->out_sr = 44100u;
    uint64_t num = ((uint64_t)st->in_sr << 16) + (uint64_t)(st->out_sr >> 1);
    st->step_q16 = (uint32_t)dm5_udiv64(num, (uint64_t)st->out_sr);
    if (st->step_q16 == 0u) st->step_q16 = 1u;
}

void rb_dsp_init(RbDspState *st, uint32_t in_sr, uint32_t out_sr,
                 RbDspEmitFn emit_fn, void *emit_user) {
    dm5_memset(st, 0, sizeof(*st));
    st->in_sr = in_sr ? in_sr : 44100u;
    st->out_sr = out_sr ? out_sr : 44100u;
    st->sample_depth = 28;
    st->stereo_mode = RB_STEREO_INTERLEAVED;
    st->dither_rng = 0x12345678u;
    st->emit_fn = emit_fn;
    st->emit_user = emit_user;
    update_step(st);
}

void rb_dsp_reset(RbDspState *st) {
    st->phase_q16 = 0u;
    dm5_memset(st->hist_l, 0, sizeof(st->hist_l));
    dm5_memset(st->hist_r, 0, sizeof(st->hist_r));
    st->hist_primed = 0;
    st->dither_prev = 0;
}

void rb_dsp_set_input_sr(RbDspState *st, uint32_t in_sr) {
    if (in_sr == 0u) return;
    if (st->in_sr != in_sr) {
        st->in_sr = in_sr;
        update_step(st);
    }
}

void rb_dsp_set_depth(RbDspState *st, int depth) {
    if (depth >= 8 && depth <= 31) {
        st->sample_depth = depth;
    }
}

void rb_dsp_set_stereo_mode(RbDspState *st, RbStereoMode mode) {
    st->stereo_mode = mode;
}

static inline void read_in_frame(const RbDspState *st, const void *ch1, const void *ch2,
                                 uint32_t i, int32_t *out_l, int32_t *out_r) {
    int depth = st->sample_depth;
    if (depth <= 16) {
        const int16_t *p1 = (const int16_t *)ch1;
        const int16_t *p2 = (const int16_t *)ch2;
        if (st->stereo_mode == RB_STEREO_MONO || (!p2 && st->stereo_mode == RB_STEREO_NONINTERLEAVED)) {
            int32_t m = norm_to_q28((int32_t)p1[i], depth);
            *out_l = m;
            *out_r = m;
        } else if (st->stereo_mode == RB_STEREO_INTERLEAVED) {
            *out_l = norm_to_q28((int32_t)p1[i * 2u], depth);
            *out_r = norm_to_q28((int32_t)p1[i * 2u + 1u], depth);
        } else {
            *out_l = norm_to_q28((int32_t)p1[i], depth);
            *out_r = norm_to_q28((int32_t)p2[i], depth);
        }
    } else {
        const int32_t *p1 = (const int32_t *)ch1;
        const int32_t *p2 = (const int32_t *)ch2;
        if (st->stereo_mode == RB_STEREO_MONO || (!p2 && st->stereo_mode == RB_STEREO_NONINTERLEAVED)) {
            int32_t m = norm_to_q28(p1[i], depth);
            *out_l = m;
            *out_r = m;
        } else if (st->stereo_mode == RB_STEREO_INTERLEAVED) {
            *out_l = norm_to_q28(p1[i * 2u], depth);
            *out_r = norm_to_q28(p1[i * 2u + 1u], depth);
        } else {
            *out_l = norm_to_q28(p1[i], depth);
            *out_r = norm_to_q28(p2[i], depth);
        }
    }
}

int rb_dsp_process(RbDspState *st, const void *ch1, const void *ch2, uint32_t count) {
    if (!st || !ch1 || count == 0u || !st->emit_fn) return 0;

    uint32_t out_n = 0u;

    /* Fast path: exact rate match (no resampling needed!) */
    if (st->in_sr == st->out_sr) {
        if (st->sample_depth <= 16 && st->stereo_mode == RB_STEREO_INTERLEAVED) {
            /* Direct int16_t interleaved stereo passthrough (e.g. Opus 48 kHz @ 48 kHz!) */
            st->out_frames_total += count;
            return st->emit_fn((const int16_t *)ch1, count, st->emit_user);
        }

        for (uint32_t i = 0; i < count; i++) {
            int32_t l_q28, r_q28;
            read_in_frame(st, ch1, ch2, i, &l_q28, &r_q28);
            g_dsp_stage_buf[out_n * 2u]      = q28_to_s16_dither(st, l_q28);
            g_dsp_stage_buf[out_n * 2u + 1u] = q28_to_s16_dither(st, r_q28);
            out_n++;
            if (out_n == RB_DSP_CHUNK_FRAMES) {
                st->out_frames_total += out_n;
                int rc = st->emit_fn(g_dsp_stage_buf, out_n, st->emit_user);
                if (rc != 0) return rc;
                out_n = 0u;
            }
        }
        if (out_n > 0u) {
            st->out_frames_total += out_n;
            return st->emit_fn(g_dsp_stage_buf, out_n, st->emit_user);
        }
        return 0;
    }

    /* Resampling path: phase-continuous 4-point cubic Hermite interpolation */
    uint32_t step = st->step_q16;
    uint32_t phase = st->phase_q16;

    for (uint32_t i = 0; i < count; i++) {
        int32_t l_q28, r_q28;
        read_in_frame(st, ch1, ch2, i, &l_q28, &r_q28);

        if (!st->hist_primed) {
            st->hist_l[0] = st->hist_l[1] = st->hist_l[2] = st->hist_l[3] = l_q28;
            st->hist_r[0] = st->hist_r[1] = st->hist_r[2] = st->hist_r[3] = r_q28;
            st->hist_primed = 1;
            phase = 0u;
        } else {
            st->hist_l[0] = st->hist_l[1];
            st->hist_l[1] = st->hist_l[2];
            st->hist_l[2] = st->hist_l[3];
            st->hist_l[3] = l_q28;

            st->hist_r[0] = st->hist_r[1];
            st->hist_r[1] = st->hist_r[2];
            st->hist_r[2] = st->hist_r[3];
            st->hist_r[3] = r_q28;
        }

        /* Emit all output samples falling in [0, 1.0) between hist[1] and hist[2] */
        while (phase < 0x10000u) {
            int32_t ol = hermite_q28(st->hist_l[0], st->hist_l[1], st->hist_l[2], st->hist_l[3], phase);
            int32_t or_ = hermite_q28(st->hist_r[0], st->hist_r[1], st->hist_r[2], st->hist_r[3], phase);
            g_dsp_stage_buf[out_n * 2u]      = q28_to_s16_dither(st, ol);
            g_dsp_stage_buf[out_n * 2u + 1u] = q28_to_s16_dither(st, or_);
            out_n++;
            phase += step;

            if (out_n == RB_DSP_CHUNK_FRAMES) {
                st->out_frames_total += out_n;
                int rc = st->emit_fn(g_dsp_stage_buf, out_n, st->emit_user);
                if (rc != 0) {
                    st->phase_q16 = phase;
                    return rc;
                }
                out_n = 0u;
            }
        }
        phase -= 0x10000u;
    }

    st->phase_q16 = phase;
    if (out_n > 0u) {
        st->out_frames_total += out_n;
        return st->emit_fn(g_dsp_stage_buf, out_n, st->emit_user);
    }
    return 0;
}
