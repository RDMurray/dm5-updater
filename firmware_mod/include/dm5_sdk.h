#ifndef DM5_SDK_H
#define DM5_SDK_H

#include <stddef.h>
#include <stdint.h>

/* ---- Firmware constants ---- */
#define DM5_STAGE_HOME            0x05
#define DM5_STAGE_PICTURE_BROWSER 0x0E

#define DM5_HOME_LIST_WIDGET      0x8001
#define DM5_PICT_HEADER_WIDGET    0x3057
#define DM5_PICT_LIST_WIDGET      0x8009
#define DM5_PREF_PLAY_LIST_WIDGET 0x800E
#define DM5_SOFTKEY_F1            0x4001
#define DM5_SOFTKEY_F2            0x4002
#define DM5_SOFTKEY_F3            0x4003

/* Softkey string IDs from PictureBrowser / Recorder (FUN_3020fc1c) */
#define DM5_STR_SOFTKEY_HOME      0x0197
#define DM5_STR_SOFTKEY_LIST      0x0198
#define DM5_STR_SOFTKEY_ERASE     0x01AC
#define DM5_STR_SOFTKEY_MENU      0x01A2

#define DM5_MOUNT_VOL_MASK_ADDR   ((volatile uint32_t *)0x30daa994)
#define DM5_VOL_BIT_SD            (1u << 0)  /* D: microSD mounted */
#define DM5_VOL_BIT_EMMC          (1u << 1)  /* C:/B:/A: internal eMMC mounted */

/* Hardware REC/PLAY LEDs (GIO Bank 0 pins 14 & 15, verified in olympus_dm5.c) */
#define DM5_GIO0_E1_ADDR          ((volatile uint32_t *)0xC0050000)
#define DM5_GIO0_OL_ADDR          ((volatile uint32_t *)0xC0050008)
#define DM5_LED_REC_PIN           14u
#define DM5_LED_PLAY_PIN          15u

/* FAT attribute flags */
#define FAT_ATTR_READONLY         0x01
#define FAT_ATTR_HIDDEN           0x02
#define FAT_ATTR_SYSTEM           0x04
#define FAT_ATTR_VOLUME           0x08
#define FAT_ATTR_DIR              0x10

/* GEAL event types & key codes (verified from Home.c 0x301b865a & PictureBrowser.c 0x301ac968) */
#define DM5_EV_KEY                8
#define DM5_KEY_UP                0x02
#define DM5_KEY_DOWN              0x03
#define DM5_KEY_LEFT              0x04
#define DM5_KEY_RIGHT             0x05
#define DM5_KEY_OK                0x06
#define DM5_KEY_F1                0x07
#define DM5_KEY_F2                0x08
#define DM5_KEY_F3                0x09
#define DM5_KEY_STOP              0x0A
#define DM5_KEY_REC               0x0B
#define DM5_KEY_VOICE             0x0C
#define DM5_KEY_MENU              0x0D
#define DM5_KEY_UP_REP            0x0F
#define DM5_KEY_DOWN_REP          0x10
#define DM5_KEY_LEFT_REP          0x11
#define DM5_KEY_RIGHT_REP         0x12
#define DM5_EV_SD_CHANGED_1       0x39
#define DM5_EV_SD_CHANGED_2       0x3B

/* ---- Structs ---- */
typedef struct ShellNode {
    struct ShellNode *next;
    int (*handler)(int argc, char **argv);
} ShellNode;

typedef struct {
    void (*on_enter)(void);
    void (*on_exit)(void);
    void (*on_event)(int16_t *ev);
    void *reserved[3];
    int  (*on_stage_msg)(int msg, int a1, int a2, int a3);
} GealStageCallbacks;

typedef struct __attribute__((packed)) {
    uint8_t  search_mask;      /* +0x000: search filter mask (copied from param_3[0x451]) */
    uint8_t  _pad001;          /* +0x001 */
    uint16_t time;             /* +0x002 */
    uint16_t date;             /* +0x004 */
    uint16_t _pad006;          /* +0x006 */
    uint32_t size;             /* +0x008 */
    uint8_t  attr;             /* +0x00C: real FAT entry attribute (0x10=DIR, 0x20=ARCH, 0x02=HID, 0x04=SYS) */
    char     short_name[13];   /* +0x00D: 8.3 ASCII name */
    uint8_t  lfn_raw[0x20A];   /* +0x01A..+0x223 */
    uint16_t short_name_w[13]; /* +0x224..+0x23D */
    uint16_t lfn_w[256];       /* +0x23E..+0x43D: UTF-16LE LFN */
    uint8_t  _pad43e[2];       /* +0x43E..+0x43F */
    uint8_t  handle[0x180];    /* +0x440..+0x5BF: internal FAT search handle */
} FatFindCtxW;

_Static_assert(offsetof(FatFindCtxW, size) == 0x008, "FatFindCtxW.size offset mismatch");
_Static_assert(offsetof(FatFindCtxW, attr) == 0x00C, "FatFindCtxW.attr offset mismatch");
_Static_assert(offsetof(FatFindCtxW, short_name) == 0x00D, "FatFindCtxW.short_name offset mismatch");
_Static_assert(offsetof(FatFindCtxW, short_name_w) == 0x224, "FatFindCtxW.short_name_w offset mismatch");
_Static_assert(offsetof(FatFindCtxW, lfn_w) == 0x23E, "FatFindCtxW.lfn_w offset mismatch");
_Static_assert(offsetof(FatFindCtxW, handle) == 0x440, "FatFindCtxW.handle offset mismatch");

typedef struct __attribute__((packed)) {
    uint64_t max_time_sec;   /* +0x00 */
    uint32_t bitrate_kbps;   /* +0x08 */
    uint32_t samplerate_hz;  /* +0x0C */
    uint8_t  _pad10[0x0C];   /* +0x10..+0x1B */
    uint16_t channels;       /* +0x1C: 1=mono, 2=stereo */
    uint16_t format;         /* +0x1E: 4=WAV, 1=WMA, 2=MP3 */
    uint16_t _pad20;         /* +0x20 */
    uint16_t sub_opt1;       /* +0x22 */
    uint16_t sub_opt2;       /* +0x24 */
    char     filename[0x40]; /* +0x26 */
    char     pathname[0x100];/* +0x66 (no trailing slash) */
    uint8_t  _pad166[0x02];  /* +0x166..+0x167 */
} AudEncStartReq;

_Static_assert(sizeof(AudEncStartReq) == 0x168, "AudEncStartReq size mismatch");
_Static_assert(offsetof(AudEncStartReq, filename) == 0x26, "AudEncStartReq.filename offset mismatch");
_Static_assert(offsetof(AudEncStartReq, pathname) == 0x66, "AudEncStartReq.pathname offset mismatch");

typedef struct {
    void    *exinf;     /* +0x00 */
    uint32_t tskatr;    /* +0x04: e.g. 0x1041 (TA_HLNG|TA_DSNAME|...) */
    void    *task;      /* +0x08: entry function void (*)(int stacd, void *exinf) */
    int32_t  itskpri;   /* +0x0C: initial priority */
    int32_t  stksz;     /* +0x10: stack size in bytes */
    int32_t  sstksz;    /* +0x14: system stack size (0) */
    void    *stkptr;    /* +0x18: user stack pointer (0 = kernel alloc) */
    void    *uatb;      /* +0x1C: 0 */
    int32_t  lsid;      /* +0x20: 0 */
    int32_t  resid;     /* +0x24: 0 */
    char     dsname[8]; /* +0x28: 8-byte task name */
} TkCtsk;

typedef struct {
    void    *exinf;     /* +0x00 */
    uint32_t flgatr;    /* +0x04: 0 = TA_TFIFO */
    uint32_t iflgptn;   /* +0x08: initial flag pattern */
} TkCflg;

/* ---- Firmware API declarations (via fw_stubs.S) ---- */
extern void *firmware_malloc(size_t sz);
extern void  firmware_free(void *ptr);
extern int   tk_cre_tsk(const TkCtsk *pk_ctsk);
extern int   tk_sta_tsk(int tskid, int stacd);
extern int   tk_ter_tsk(int tskid);
extern int   tk_del_tsk(int tskid);
extern void  tk_ext_tsk(void);
extern int   tk_cre_flg(const TkCflg *pk_cflg);
extern int   tk_del_flg(int flgid);
extern int   tk_set_flg(int flgid, uint32_t setptn);
extern int   tk_clr_flg(int flgid, uint32_t clrptn);
extern int   tk_wai_flg(int flgid, uint32_t waiptn, uint32_t wfmode, uint32_t *p_flgptn, int tmout);
extern int   tk_rcv_mbx(int mbxid, void **ppk_msg, int tmout);
extern int   tk_snd_mbx(int mbxid, void *pk_msg);
extern int   tk_dly_tsk(int dlytim);
extern int   tk_cre_mbx(void *pk_cmbx);
extern int   tk_del_mbx(int mbxid);
extern int   tk_ref_mbx(int mbxid, void *pk_rmbx);
extern int   tk_ref_tsk(int tskid, void *pk_rtsk);
extern int   tk_get_otm(void *pk_tim);

extern void  fw_shell_add_node(ShellNode *node);
extern void  fw_shell_del_node(ShellNode *node);
extern void  update_log_printf(const char *s);
extern int   update_snprintf(char *buf, size_t sz, const char *fmt, ...);
extern int   fw_syscnt_notify(int a, uint32_t mask);
extern uint32_t fw_get_audio_status(void);
extern int   fw_rtc_get_datetime(void *out_dt);
extern int   fw_codec_clk_lock(int lock);

extern uint32_t fw_get_model_code(void);
extern int      fw_is_simple_mode(void);
extern int      fw_get_pref_storage(void);
extern void     fw_save_params(void);
extern uint8_t  fw_is_voice_guide_on(void);
extern int      fw_set_volume(uint32_t vol, int save_to_flash);

extern int   fw_trgt_change_stage(int zero, uint16_t stage_id, int flag);
extern int   fw_change_stage_wrap(int ctx, uint16_t stage_id, int flag);
extern int   fw_set_active_app_mode(uint16_t mode_id);
extern int   fw_trgt_redraw(int layer_id);
extern int   fw_default_sys_event(int16_t *ev);
extern void *fw_geal_get_layer_info(int idx);
extern uint8_t *fw_geal_find_widget(uint16_t widget_id);
extern void  fw_geal_set_timer(int id, int ms);
extern void  fw_geal_stop_timer(int id);
extern int   fw_geal_get_text_enc(void);
extern void  fw_geal_set_label_enc(uint16_t widget_id, int enc);
extern void  fw_geal_norm_text(uint16_t *dst, const uint16_t *src, int enc);
extern void  fw_geal_set_label_utf16(uint16_t widget_id, const uint16_t *utf16);
extern void  fw_geal_set_label_strid(uint16_t widget_id, int str_id);
extern void  fw_geal_set_label_color(uint16_t widget_id, uint32_t color, int flag);
extern void  fw_geal_set_label_align(uint16_t widget_id, int align);
extern void  fw_geal_set_label_scroll(uint16_t widget_id, int flag);
extern uint32_t fw_geal_get_theme_color(int idx);
extern void  fw_geal_set_icon(uint16_t widget_id, int icon_id);
extern void  fw_geal_set_list_color(uint16_t list_id, uint32_t color, int flag);
extern void  fw_geal_set_softkey_strid(uint16_t widget_id, int str_id);
extern void  fw_geal_widget_show(uint16_t widget_id, int flags);
extern void  fw_geal_widget_hide(uint16_t widget_id, int flags);
extern void  fw_geal_list_clear(uint16_t list_id);
extern void  fw_geal_list_add_item(uint16_t list_id);
extern void  fw_geal_list_move_cursor(uint16_t list_id, int dir);
extern void  fw_geal_list_set_cursor(uint16_t list_id, int idx);
extern int   fw_geal_list_get_cursor(uint16_t list_id);
extern int   fw_geal_list_get_top(uint16_t list_id);
extern void  fw_geal_list_set_top(uint16_t list_id, int top);
extern int   fw_geal_list_get_count(uint16_t list_id);
extern void  fw_geal_beep(int mask);
extern void  fw_geal_status_bar_init(void);
extern void  fw_geal_status_bar_exit(void);
extern int   fw_geal_stage_get_submode(void);
extern int   fw_geal_set_submode(int submode);
extern int   fw_popup_tick(int16_t *ev);
extern int   fw_popup_on_event(int16_t *ev);
extern int   fw_popup_close(void);
extern void  fw_geal_reset_repeat(void);
extern int   fw_get_stage_ctx(int idx);

extern void  fw_home_on_enter(void);
extern void  fw_home_on_exit(void);
extern void  fw_home_on_event(int16_t *ev);
extern int   fw_home_on_stage_msg(int msg, int a1, int a2, int a3);
extern int   fw_home_get_item_id(int idx);

extern void  fw_pic_on_enter(void);
extern void  fw_pic_on_exit(void);
extern void  fw_pic_on_event(int16_t *ev);
extern int   fw_pic_on_stage_msg(int msg, int a1, int a2, int a3);

extern void  fw_pref_play_on_enter(void);
extern void  fw_pref_play_on_exit(void);
extern void  fw_pref_play_on_event(int16_t *ev);
extern int   fw_pref_play_on_stage_msg(int msg, int a1, int a2, int a3);
extern int   fw_pref_play_is_enabled(int idx);
extern int   fw_pref_play_get_guide_id(int idx);
extern int   fw_pref_play_get_prm_strid(int idx);
extern void  fw_geal_set_label_strid2(uint16_t widget_id, int str_id);
extern void *fw_geal_get_layer_by_id(int layer_id);

extern void  fw_pref_datetime_on_event(int16_t *ev);
extern void  fw_pref_dt_inc(void);
extern void  fw_pref_dt_dec(void);
extern int   fw_pref_dt_prev_field(int field);
extern int   fw_pref_dt_next_field(int field);
extern void  fw_pref_dt_reset_blink(void);
extern void  fw_pref_dt_draw_digits(void);
extern void  fw_pref_dt_move_arrows(void);
extern void  fw_pref_dt_update_f2(void);
extern void  fw_pref_dt_layout_date(void);
extern void  fw_pref_dt_layout_ampm(void);
extern int   fw_pref_dt_matches_init(void);
extern int   fw_geal_repeat_get(void);
extern int   fw_geal_repeat_inc(void);
extern int   fw_get_date_format(void);
extern void  fw_set_date_format(int fmt);
extern int   fw_get_time_format(void);
extern void  fw_set_time_format(int fmt);
extern void  fw_status_bar_refresh_time(void);
extern uint32_t fw_get_tts_lang(void);

extern void *firmware_fopen(const char *path, const char *mode);
extern void *firmware_wfopen(const uint16_t *path, const uint16_t *mode);
extern int   firmware_fclose(void *fp);
extern size_t firmware_fwrite(const void *buf, size_t sz, size_t n, void *fp);
extern size_t firmware_fread(const void *buf, size_t sz, size_t n, void *fp);
/* Olympus FATFS fseek whence values (verified from 0x301ec11c: 0=CUR, 1=END, 2=SET) */
#define DM5_SEEK_CUR              0
#define DM5_SEEK_END              1
#define DM5_SEEK_SET              2

extern int   firmware_fseek(void *fp, long off, int whence);
extern int   fat_find_first_w(const uint16_t *pattern, uint32_t attr, FatFindCtxW *ctx);
extern int   fat_find_next_w(FatFindCtxW *ctx);
extern void  fat_find_close_w(FatFindCtxW *ctx);
extern int   fat_stat_w(const uint16_t *path, void *stat_buf);
extern int   fat_mkdir_w(const uint16_t *path);
extern int   fat_rmdir_w(const uint16_t *path);
extern int   fat_unlink_w(const uint16_t *path);
extern int   fat_rename_w(const uint16_t *old_path, const uint16_t *new_path);
extern int   fw_fsremain(int drive_char, uint32_t out_info[3]);
extern int   fw_sd_card_detect(void);
extern void  fw_str_to_utf16(uint16_t *dst, const char *src, int max1, int max2, int flags);
extern uint32_t fw_utf16_len(const uint16_t *s);

extern int   AudCtrlSetCodecClock(int mode, uint32_t sr);
extern int   AudCtrlRenderFile(const uint16_t *utf16_path, int notify_mbx, void *opts, void **out_handle);
extern int   AudCtrlRenderStream(int notify_mbx, void *opts, void **out_handle);
extern int   AudCtrlSetNotifyMbx(void *handle, int mbx_id);
extern int   AudCtrlRun(void *handle);
extern int   AudCtrlPause(void *handle);
extern int   AudCtrlStop(void *handle);
extern int   AudCtrlPushPcmBuffer(void *handle, void *pcm_pkt);
extern int   AudCtrlSetPosition(void *handle, void *ctx, uint32_t lo, uint32_t hi);
extern int   AudCtrlGetPosition(void *handle, uint64_t *out_ms);
extern int   AudCtrlRelNotifyMsg(void *handle, void *msg);
extern int   AudCtrlSetVolume(void *handle, uint32_t vol);
extern int   AudCtrlSetSpeed(void *handle, int speed_pct);
/* Nuance vmobile_ttsSetParamList wrapper (ARM, FUN_30332670): entries 0x82 B, type@+0, u16 value@+2 */
extern int   vmobile_set_param_list(uint32_t h0, uint32_t h1, const void *list, uint32_t count);
extern int   AudCtrlCloseHandle(void *handle);
extern int   fw_play_opt_get1(void);
extern int   fw_play_opt_get2(void);
extern int   fw_play_opt_get3(void);
extern int   fw_play_opt_get4(void);
extern int   fw_play_opt_eq_on(void);
extern int   fw_play_opt_speed(void);

extern int   AudRec_Start(const AudEncStartReq *req);
extern int   AudRec_Stop(uint64_t *out_time, int mode);
extern int   AudRec_Pause(uint64_t *out_time);
extern int   AudRec_Resume(uint64_t *out_time);
extern uint32_t fw_get_user_rec_format(void);
extern uint32_t fw_get_rec_wav_cfg(void);
extern uint32_t fw_get_rec_wma_cfg(void);
extern uint32_t fw_get_rec_mp3_cfg(void);

extern int   fw_voice_guide_or_beep(uint16_t guide_id, int fallback_beep_mask);
extern int   TTS_SpeakGuideID(uint16_t bank, uint16_t guide_id);
extern int   TTS_SpeakUTF16(const uint16_t *utf16, int char_len);
extern int   TTS_SpeakUTF16_Alt(const uint16_t *utf16, int char_len);
extern int   TTS_SpeakUTF16_Force(const uint16_t *utf16, int char_len);
extern int   TTS_Stop(void);
extern void  fw_audio_stop_notify(void);
extern int   fw_tts_wait_busy_flag(void);
extern int   fw_get_headphone_flag(void);
extern int   fw_tts_get_vol_level(void);
extern int   fw_tts_vol_from_level(uint32_t level);
extern int   fw_tts_get_speed(void);
extern void  fw_codec_set_dac_vol(uint32_t vol, int hp_flag);
extern void  fw_tts_syscnt_release(void);

/* ---- Overlay utility helpers (overlay_crt.c) ---- */
void  *dm5_memset(void *dst, int c, size_t n);
void  *dm5_memcpy(void *dst, const void *src, size_t n);
int    dm5_strcmp(const char *a, const char *b);
int    dm5_strcasecmp(const char *a, const char *b);
size_t dm5_strlen(const char *s);
size_t dm5_utf16_len(const uint16_t *s);
size_t dm5_ascii_to_utf16(uint16_t *dst, size_t max_chars, const char *src);
size_t dm5_utf16_to_ascii(char *dst, size_t max_bytes, const uint16_t *src);
void   dm5_utf16_copy(uint16_t *dst, size_t max_chars, const uint16_t *src);
void   dm5_utf16_append(uint16_t *dst, size_t max_chars, const uint16_t *src);
void   dm5_utf16_append_ascii(uint16_t *dst, size_t max_chars, const char *src);
int    dm5_utf16_cmp(const uint16_t *a, const uint16_t *b);
int    dm5_utf16_casecmp(const uint16_t *a, const uint16_t *b);
void   dm5_path_slashes_to_backslashes(uint16_t *path_w);
uint64_t dm5_udiv64(uint64_t n, uint64_t d);
void   dm5_set_led(uint32_t pin, int on);
void   dm5_log(const char *s);
void   dm5_log_line(const char *s);

#endif /* DM5_SDK_H */
