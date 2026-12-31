#ifndef RB_PLAYER_H
#define RB_PLAYER_H

#include "folder_mode.h"

/* Specific Rockbox codec entry selector (resolved from extension + file header) */
typedef enum {
    RB_CODEC_NONE = 0,
    RB_CODEC_WAV,
    RB_CODEC_AIFF,
    RB_CODEC_FLAC,
    RB_CODEC_VORBIS,
    RB_CODEC_OPUS,
    RB_CODEC_AAC_M4A,
    RB_CODEC_AAC_RAW,
    RB_CODEC_ALAC,
    RB_CODEC_WAVPACK,
    RB_CODEC_MPA,
} RbCodecId;

typedef struct {
    RbCodecId codec_id;
    uint32_t  filesize;
    uint32_t  frequency;
    uint32_t  channels;
    uint32_t  bits_per_sample;
    uint32_t  bitrate_kbps;
    uint32_t  length_ms;
    uint32_t  first_frame_offset;
    uint32_t  samples_total;
    uint8_t   layer;      /* MPEG layer: 0=L1, 1=L2, 2=L3 */
    uint8_t   vbr;
} RbTrackMeta;

/* ---- rb_dsp.c ---- */
typedef enum {
    RB_STEREO_INTERLEAVED    = 0,
    RB_STEREO_NONINTERLEAVED = 1,
    RB_STEREO_MONO           = 2,
} RbStereoMode;

typedef int (*RbDspEmitFn)(const int16_t *stereo_pcm, uint32_t frames, void *user);

typedef struct {
    uint32_t     in_sr;
    uint32_t     out_sr;
    uint32_t     step_q16;    /* (in_sr << 16) / out_sr */
    uint32_t     phase_q16;
    int          sample_depth; /* <= 16: int16_t input; > 16: int32_t Q(depth) input */
    RbStereoMode stereo_mode;
    int32_t      hist_l[4];   /* [0]=x[-2], [1]=x[-1], [2]=x[0], [3]=x[1] for Hermite */
    int32_t      hist_r[4];
    int          hist_primed;
    uint32_t     dither_rng;
    int32_t      dither_prev;
    uint64_t     out_frames_total;
    RbDspEmitFn  emit_fn;
    void        *emit_user;
} RbDspState;

uint32_t rb_choose_hw_rate(uint32_t src_sr);
void     rb_dsp_init(RbDspState *st, uint32_t in_sr, uint32_t out_sr,
                     RbDspEmitFn emit_fn, void *emit_user);
void     rb_dsp_reset(RbDspState *st);
void     rb_dsp_set_input_sr(RbDspState *st, uint32_t in_sr);
void     rb_dsp_set_depth(RbDspState *st, int depth);
void     rb_dsp_set_stereo_mode(RbDspState *st, RbStereoMode mode);
int      rb_dsp_process(RbDspState *st, const void *ch1, const void *ch2, uint32_t count);

/* ---- rb_metadata.c ---- */
int         rb_probe_track(const uint16_t *utf16_path, AudioFmt hint_fmt, RbTrackMeta *out);
const char *rb_codec_name(RbCodecId id);
uint32_t    rb_probe_mp3_samplerate(const uint16_t *utf16_path);
uint32_t    rb_probe_wma_duration_ms(const uint16_t *utf16_path);
uint32_t    rb_probe_audio_duration_ms(const uint16_t *utf16_path, AudioFmt hint_fmt);

/* ---- rb_player.c ---- */
int      rb_player_start(const uint16_t *utf16_path, AudioFmt hint_fmt);
int      rb_player_start_at(const uint16_t *utf16_path, AudioFmt hint_fmt, uint32_t start_pos_ms);
int      rb_player_toggle_pause(void);
int      rb_player_restart(void);
int      rb_player_seek_to_ms(uint32_t target_ms);
int      rb_player_seek_delta_ms(int delta_ms);
int      rb_player_stop(void);
int      rb_player_is_active(void);
int      rb_player_is_paused(void);
void     rb_player_poll_tick(void);
uint64_t rb_player_pos_ms(void);
uint32_t rb_player_duration_ms(void);
uint32_t rb_player_elapsed_sec(void);
void     rb_player_set_seek_mode(int active);
void     rb_player_set_volume(int vol);
void     rb_player_format_info(char *out, size_t out_sz);
void     rb_player_format_speech(char *out, size_t out_sz);

/* ---- Per-codec entry points (compiled from Rockbox lib/rbcodec/codecs) ---- */
int rb_wav_codec_main(int reason);
int rb_wav_codec_run(void);
int rb_aiff_codec_main(int reason);
int rb_aiff_codec_run(void);
int rb_flac_codec_main(int reason);
int rb_flac_codec_run(void);
int rb_vorbis_codec_main(int reason);
int rb_vorbis_codec_run(void);
int rb_opus_codec_main(int reason);
int rb_opus_codec_run(void);
int rb_aac_codec_main(int reason);
int rb_aac_codec_run(void);
int rb_aac_bsf_codec_main(int reason);
int rb_aac_bsf_codec_run(void);
int rb_alac_codec_main(int reason);
int rb_alac_codec_run(void);
int rb_wavpack_codec_main(int reason);
int rb_wavpack_codec_run(void);
int rb_mpa_codec_main(int reason);
int rb_mpa_codec_run(void);

#endif /* RB_PLAYER_H */
