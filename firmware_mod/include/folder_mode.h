#ifndef FOLDER_MODE_H
#define FOLDER_MODE_H

#include "dm5_sdk.h"

#define FMODE_MAX_ENTRIES   512
#define FMODE_MAX_NAME      120
#define FMODE_MAX_PATH      260
#define FMODE_MAX_DEPTH     16

typedef enum {
    AUDIO_FMT_NONE = 0,
    AUDIO_FMT_WAV  = 1,
    AUDIO_FMT_MP3  = 2,
    AUDIO_FMT_WMA  = 3,
    AUDIO_FMT_FLAC = 4,
    AUDIO_FMT_OGG  = 5,
    AUDIO_FMT_OPUS = 6,
    AUDIO_FMT_M4A  = 7, /* .m4a / .mp4 / .aac */
    AUDIO_FMT_AIFF = 8, /* .aif / .aiff */
    AUDIO_FMT_WV   = 9, /* .wv (WavPack) */
} AudioFmt;

typedef enum {
    MP3_DEC_DSP     = 0, /* Stock SPXK701 DSP (default) */
    MP3_DEC_ROCKBOX = 1, /* Rockbox libmad software decoder */
} Mp3DecoderPref;

typedef enum {
    FMODE_STATE_BROWSE         = 0,
    FMODE_STATE_CONTEXT_MENU   = 1,
    FMODE_STATE_CONFIRM_DELETE = 2,
    FMODE_STATE_PLAYING        = 3,
    FMODE_STATE_PLAY_PAUSED    = 4,
    FMODE_STATE_PLAY_STOPPED   = 5,
    FMODE_STATE_RECORDING      = 6,
    FMODE_STATE_REC_PAUSED     = 7,
    FMODE_STATE_TEXT_EDIT      = 8,
} FolderModeState;

typedef struct {
    uint16_t name_w[FMODE_MAX_NAME];
    char     short_name[14];
    uint32_t size;
    uint8_t  is_dir;
    uint8_t  is_drive;
    uint8_t  drive_letter; /* 'C' or 'D' when is_drive */
    uint8_t  audio_fmt;    /* AudioFmt */
} FolderEntry;

/* ---- Global state flags shared between home_hook.c and folder_stage.c ---- */
extern int g_folder_mode_active;
extern int g_returning_from_folder_mode;
extern int g_on_home_screen;

/* ---- tts_helper.c & tts_stream.c ---- */
void fmode_tts_stop(void);
void fmode_tts_speak_ascii(const char *text);
void fmode_tts_speak_utf16(const uint16_t *text_w);
void fmode_tts_speak_prefix_utf16(const char *prefix_ascii, const uint16_t *name_w);
void fmode_tts_mark_enqueue(void);
void fmode_tts_set_speed_override(uint32_t pct);
void fmode_tts_format_stats(char *out, size_t out_sz);

/* ---- home_hook.c, clock_hook.c & pref_play_hook.c ---- */
int  home_folder_idx(void);
void home_launch_folder_mode(void);
void fmode_clock_format_state(char *out, size_t out_sz);
void fmode_pref_play_format_state(char *out, size_t out_sz);

/* ---- fs_browser.c & persistent config ---- */
void fmode_cfg_load(void);
void fmode_cfg_save(void);
Mp3DecoderPref fmode_cfg_get_mp3_decoder(void);
void fmode_cfg_set_mp3_decoder(Mp3DecoderPref pref);
AudioFmt fs_detect_audio_fmt(const uint16_t *name_w);
int  fs_is_sd_mounted(void);
int  fs_is_emmc_mounted(void);
void fs_browser_init(void);
void fs_browser_save_config(void);
int  fs_browser_depth(void);
char fs_browser_drive_letter(void);
const uint16_t *fs_browser_cur_dir_w(void);
const char     *fs_browser_cur_dir_83(void);
int  fs_browser_count(void);
const FolderEntry *fs_browser_entry(int idx);
int  fs_browser_refresh(void);
int  fs_browser_enter_index(int idx);
int  fs_browser_go_up(int *out_prev_cursor);
void fs_browser_go_drive_picker(void);
int  fs_browser_build_entry_path_w(int idx, uint16_t *out_w, size_t max_chars);
int  fs_browser_create_folder(const uint16_t *name_w, int *out_new_idx, char *err_msg, size_t err_sz);
int  fs_browser_rename_entry(int idx, const uint16_t *new_name_w, int *out_new_idx, char *err_msg, size_t err_sz);
int  fs_browser_delete_entry(int idx, char *err_msg, size_t err_sz);
int  fs_browser_find_name(const uint16_t *name_w);
void fs_browser_format_storage_info(char *out, size_t out_sz);

/* ---- text_editor.c ---- */
#define TEXT_EDIT_MAX_ROWS 7

typedef enum {
    TEXT_EDIT_SET_LOWER  = 0, /* a-z */
    TEXT_EDIT_SET_UPPER  = 1, /* A-Z */
    TEXT_EDIT_SET_DIGITS = 2, /* 0-9 */
    TEXT_EDIT_SET_SYM    = 3, /* ' ' _ - . ( ) ! & $ @ # + ' , */
} TextEditCharset;

typedef struct {
    /* Return 0 to accept & close editor; non-zero to stay open with err_msg spoken/shown. */
    int  (*on_commit)(const uint16_t *full_name_w, char *err_msg, size_t err_sz);
    void (*on_cancel)(void);
    void (*on_redraw)(void);
} TextEditCallbacks;

void text_editor_open(const char *title,
                      const uint16_t *initial_w,
                      const uint16_t *suffix_w,
                      size_t max_chars,
                      TextEditCharset initial_set,
                      const TextEditCallbacks *cbs);
void text_editor_close(void);
int  text_editor_is_active(void);
void text_editor_handle_key(uint16_t key, int16_t *ev);
void text_editor_on_timer(void);
void text_editor_render(uint16_t *hdr_out, size_t hdr_sz,
                        uint16_t rows_out[TEXT_EDIT_MAX_ROWS][128],
                        int *row_count_out,
                        int *highlight_row_out);
void text_editor_format_state(char *out, size_t out_sz);

/* ---- folder_stage.c ---- */
FolderModeState fmode_get_state(void);
void fmode_stage_on_enter(void);
void fmode_stage_on_exit(void);
void fmode_stage_on_event(int16_t *ev);
int  fmode_stage_on_stage_msg(int msg, int a1, int a2, int a3);
void fmode_force_stop_media(void);

/* ---- audio_player.c (Milestone 4) ---- */
int  fmode_play_start(const uint16_t *utf16_path);
int  fmode_play_start_at(const uint16_t *utf16_path, uint32_t start_pos_ms);
int  fmode_play_toggle_pause(void);
int  fmode_play_restart(void);
int  fmode_play_seek_to_ms(uint32_t target_ms);
int  fmode_play_seek_delta_ms(int delta_ms);
int  fmode_play_stop(void);
int  fmode_play_is_active(void);
int  fmode_play_is_paused(void);
void fmode_play_poll_tick(void);
uint64_t fmode_play_pos_ms(void);
uint32_t fmode_play_duration_ms(void);
uint32_t fmode_play_elapsed_sec(void);
void fmode_play_set_seek_mode(int active);
int  fmode_play_get_volume(void);
void fmode_play_set_volume(int vol);
void fmode_play_flush_volume(void);
void fmode_play_format_info(char *out, size_t out_sz);
void fmode_play_format_speech(char *out, size_t out_sz);
uint32_t fmode_play_probe_duration_ms(const uint16_t *utf16_path);

/* ---- audio_recorder.c (Milestone 5) ---- */
int  fmode_rec_start(const uint16_t *dir_w, const char *dir_83, char drive_letter, char *err_msg, size_t err_sz);
int  fmode_rec_toggle_pause(void);
int  fmode_rec_stop(uint16_t *out_saved_name_w, size_t max_chars);
int  fmode_rec_is_active(void);
int  fmode_rec_is_paused(void);
void fmode_rec_poll_tick(void);
uint32_t fmode_rec_elapsed_sec(void);

#endif /* FOLDER_MODE_H */
