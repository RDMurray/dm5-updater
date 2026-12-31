/* ARMv6 interworking tail-call stubs for verified Olympus DM-5 v1.51 firmware APIs.
 *
 * Each stub is 8 bytes in its own GC-able section and uses `ldr pc, [pc, #-4]`,
 * which on ARMv6 (ARM1176JZF-S) automatically sets CPSR.T from bit 0 while
 * preserving r0-r3, sp, and lr untouched.
 */

    .syntax unified
    .arch armv6k

.macro FW_THUMB_FN name, addr
    .section .text.stubs.\name, "ax", %progbits
    .arm
    .align 2
    .global \name
    .type \name, %function
\name:
    ldr pc, [pc, #-4]
    .word (\addr | 1)
.endm

.macro FW_ARM_FN name, addr
    .section .text.stubs.\name, "ax", %progbits
    .arm
    .align 2
    .global \name
    .type \name, %function
\name:
    ldr pc, [pc, #-4]
    .word (\addr)
.endm

/* ---- Kernel / Memory / Shell / Logging ---- */
FW_ARM_FN   firmware_malloc,          0x3012e588
FW_ARM_FN   firmware_free,            0x3012e5d4
FW_ARM_FN   tk_cre_tsk,               0x3012e5e8
FW_ARM_FN   tk_sta_tsk,               0x3012e610
FW_ARM_FN   tk_ter_tsk,               0x30141740
FW_ARM_FN   tk_del_tsk,               0x30141768
FW_ARM_FN   tk_ext_tsk,               0x303288fc
FW_ARM_FN   tk_cre_flg,               0x301417c0
FW_ARM_FN   tk_del_flg,               0x301420b8
FW_ARM_FN   tk_set_flg,               0x3013996c
FW_ARM_FN   tk_clr_flg,               0x3032175c
FW_ARM_FN   tk_wai_flg,               0x3013991c
FW_ARM_FN   tk_rcv_mbx,               0x3014164c
FW_ARM_FN   tk_snd_mbx,               0x301416bc
FW_ARM_FN   tk_dly_tsk,               0x3012ec74
FW_ARM_FN   tk_get_mpf,               0x30141684
FW_ARM_FN   tk_rel_mpf,               0x30141710
FW_ARM_FN   tk_cre_mbx,               0x30142040
FW_ARM_FN   tk_del_mbx,               0x30142068
FW_ARM_FN   tk_ref_mbx,               0x30325e54
FW_ARM_FN   tk_ref_tsk,               0x30325e84
FW_ARM_FN   tk_get_otm,               0x3014d574
FW_ARM_FN   vmobile_set_param_list,   0x30332670
FW_THUMB_FN fw_shell_add_node,        0x3012f8ac
FW_THUMB_FN fw_shell_del_node,        0x3012f8b8
FW_THUMB_FN update_log_printf,        0x3012f8c4
FW_THUMB_FN update_snprintf,          0x301399f8
FW_THUMB_FN fw_syscnt_notify,         0x30131320
FW_THUMB_FN fw_get_audio_status,      0x30131432
FW_THUMB_FN fw_rtc_get_datetime,      0x30131d9a
FW_THUMB_FN fw_codec_clk_lock,        0x30160504

/* ---- Model / Settings ---- */
FW_THUMB_FN fw_get_model_code,        0x301588c4
FW_THUMB_FN fw_is_simple_mode,        0x30158814
FW_THUMB_FN fw_get_pref_storage,      0x30157e04
FW_THUMB_FN fw_save_params,           0x30157e0a
FW_THUMB_FN fw_is_voice_guide_on,     0x30158162
FW_THUMB_FN fw_set_volume,            0x301584d6

/* ---- GEAL UI & Layout Helpers ---- */
FW_THUMB_FN fw_trgt_change_stage,     0x30214e82
FW_THUMB_FN fw_change_stage_wrap,     0x3020791e
FW_THUMB_FN fw_set_active_app_mode,   0x30207928
FW_THUMB_FN fw_trgt_redraw,           0x30215074
FW_THUMB_FN fw_default_sys_event,     0x30207ecc
FW_THUMB_FN fw_geal_get_layer_info,   0x302124ae
FW_THUMB_FN fw_geal_find_widget,      0x3021ae80
FW_THUMB_FN fw_geal_set_timer,        0x30207e92
FW_THUMB_FN fw_geal_stop_timer,       0x30207934
FW_THUMB_FN fw_geal_get_text_enc,     0x30215ea6
FW_THUMB_FN fw_geal_set_label_enc,    0x30215d70
FW_THUMB_FN fw_geal_norm_text,        0x30215eee
FW_THUMB_FN fw_geal_set_label_utf16,  0x30215d0c
FW_THUMB_FN fw_geal_set_label_strid,  0x30215cba
FW_THUMB_FN fw_geal_set_label_color,  0x30215a3a
FW_THUMB_FN fw_geal_set_label_align,  0x30215b88
FW_THUMB_FN fw_geal_set_label_scroll, 0x30215b34
FW_THUMB_FN fw_geal_get_theme_color,  0x30218b06
FW_THUMB_FN fw_geal_set_icon,         0x302101ac
FW_THUMB_FN fw_geal_set_list_color,   0x30218018
FW_THUMB_FN fw_geal_set_softkey_strid,0x3020fc1c
FW_THUMB_FN fw_geal_widget_show,      0x302166ba
FW_THUMB_FN fw_geal_widget_hide,      0x30216640
FW_THUMB_FN fw_geal_list_clear,       0x30217d2c
FW_THUMB_FN fw_geal_list_add_item,    0x30217ab4
FW_THUMB_FN fw_geal_list_move_cursor, 0x302178fe
FW_THUMB_FN fw_geal_list_set_cursor,  0x30216de2
FW_THUMB_FN fw_geal_list_get_cursor,  0x30216e14
FW_THUMB_FN fw_geal_list_get_top,     0x30217eea
FW_THUMB_FN fw_geal_list_set_top,     0x30217ec0
FW_THUMB_FN fw_geal_list_get_count,   0x30217cc6
FW_THUMB_FN fw_geal_beep,             0x3021d2e0
FW_THUMB_FN fw_geal_status_bar_init,  0x30208f78
FW_THUMB_FN fw_geal_status_bar_exit,  0x30208f4a
FW_THUMB_FN fw_geal_stage_get_submode,0x30207bfc
FW_THUMB_FN fw_geal_set_submode,      0x302078b8
FW_THUMB_FN fw_popup_tick,            0x302072ac
FW_THUMB_FN fw_popup_on_event,        0x302081e0
FW_THUMB_FN fw_popup_close,           0x3020723e
FW_THUMB_FN fw_geal_reset_repeat,     0x302088fc
FW_THUMB_FN fw_get_stage_ctx,         0x301483d8

/* ---- Stock Home.c & PictureBrowser.c Original Callbacks ---- */
FW_THUMB_FN fw_home_on_enter,         0x301b7e5e
FW_THUMB_FN fw_home_on_exit,          0x301b7eac
FW_THUMB_FN fw_home_on_event,         0x301b88b4
FW_THUMB_FN fw_home_on_stage_msg,     0x301b88ee
FW_THUMB_FN fw_home_get_item_id,      0x301b7bee
FW_THUMB_FN fw_pic_on_enter,          0x301ac5be
FW_THUMB_FN fw_pic_on_exit,           0x301ac644
FW_THUMB_FN fw_pic_on_event,          0x301acc12
FW_THUMB_FN fw_pic_on_stage_msg,      0x301acc4a

/* ---- Stock PrefPlay.c (Playback Settings Screen, Table @ 0x30c94120) ---- */
FW_THUMB_FN fw_pref_play_on_enter,    0x301a22ea
FW_THUMB_FN fw_pref_play_on_exit,     0x301a237c
FW_THUMB_FN fw_pref_play_on_event,    0x301a26da
FW_THUMB_FN fw_pref_play_on_stage_msg,0x301a2714
FW_THUMB_FN fw_pref_play_is_enabled,  0x301a217a
FW_THUMB_FN fw_pref_play_get_guide_id,0x301a212e
FW_THUMB_FN fw_pref_play_get_prm_strid,0x301a20d0
FW_THUMB_FN fw_geal_set_label_strid2, 0x30215bf8
FW_THUMB_FN fw_geal_get_layer_by_id,  0x3021279a

/* ---- Stock PrefDateTime.c (Clock Setting Screen, Stage 0x73) ---- */
FW_THUMB_FN fw_pref_datetime_on_event,0x301a38c0
FW_THUMB_FN fw_pref_dt_inc,           0x301a303a
FW_THUMB_FN fw_pref_dt_dec,           0x301a30ca
FW_THUMB_FN fw_pref_dt_prev_field,    0x301a2b3e
FW_THUMB_FN fw_pref_dt_next_field,    0x301a2aee
FW_THUMB_FN fw_pref_dt_reset_blink,   0x301a3320
FW_THUMB_FN fw_pref_dt_draw_digits,   0x301a2eee
FW_THUMB_FN fw_pref_dt_move_arrows,   0x301a2f9e
FW_THUMB_FN fw_pref_dt_update_f2,     0x301a2a38
FW_THUMB_FN fw_pref_dt_layout_date,   0x301a27d8
FW_THUMB_FN fw_pref_dt_layout_ampm,   0x301a29f4
FW_THUMB_FN fw_pref_dt_matches_init,  0x301a315a
FW_THUMB_FN fw_geal_repeat_get,       0x30208906
FW_THUMB_FN fw_geal_repeat_inc,       0x3020890c
FW_THUMB_FN fw_get_date_format,       0x30157f16
FW_THUMB_FN fw_set_date_format,       0x30157f1e
FW_THUMB_FN fw_get_time_format,       0x30157f44
FW_THUMB_FN fw_set_time_format,       0x30157f4c
FW_THUMB_FN fw_status_bar_refresh_time,0x30208d18
FW_THUMB_FN fw_get_tts_lang,          0x3015a414

/* ---- FAT & Storage (Thread-Safe UTF-16LE) ---- */
FW_THUMB_FN firmware_fopen,           0x30147406
FW_THUMB_FN firmware_wfopen,          0x30147458
FW_THUMB_FN firmware_fclose,          0x301474c4
FW_THUMB_FN firmware_fwrite,          0x301474ea
FW_THUMB_FN firmware_fread,           0x3014752e
FW_THUMB_FN firmware_fseek,           0x30147a7a
FW_THUMB_FN fat_find_first_w,         0x30147668
FW_THUMB_FN fat_find_next_w,          0x30147830
FW_THUMB_FN fat_find_close_w,         0x301478e6
FW_THUMB_FN fat_stat_w,               0x301481ce
FW_THUMB_FN fat_mkdir_w,              0x30147cc8
FW_THUMB_FN fat_rmdir_w,              0x30147d16
FW_THUMB_FN fat_unlink_w,             0x301479b4
FW_THUMB_FN fat_rename_w,             0x30147aa6
FW_THUMB_FN fw_fsremain,              0x30163cd2
FW_THUMB_FN fw_sd_card_detect,        0x3016d2be
FW_THUMB_FN fw_str_to_utf16,          0x30139a38
FW_THUMB_FN fw_utf16_len,             0x3013999c

/* ---- Playback (aud_ctrl_api.c) ---- */
FW_THUMB_FN AudCtrlSetCodecClock,     0x30218ed4
FW_THUMB_FN AudCtrlRenderFile,        0x3021903e
FW_THUMB_FN AudCtrlRenderStream,      0x3021954c
FW_THUMB_FN AudCtrlSetNotifyMbx,      0x302199a8
FW_THUMB_FN AudCtrlRun,               0x30219c4a
FW_THUMB_FN AudCtrlPause,             0x30219cc6
FW_THUMB_FN AudCtrlStop,              0x30219d42
FW_THUMB_FN AudCtrlPushPcmBuffer,     0x30219dbe
FW_THUMB_FN AudCtrlSetPosition,       0x30219ec2
FW_THUMB_FN AudCtrlGetPosition,       0x30219e96
FW_THUMB_FN AudCtrlRelNotifyMsg,      0x30219ff8
FW_THUMB_FN AudCtrlSetVolume,         0x3021a06c
FW_THUMB_FN AudCtrlSetSpeed,          0x3021a11e
FW_THUMB_FN AudCtrlCloseHandle,       0x30219838
FW_THUMB_FN fw_play_opt_get1,         0x301584d0
FW_THUMB_FN fw_play_opt_get2,         0x3014964c
FW_THUMB_FN fw_play_opt_get3,         0x301495d8
FW_THUMB_FN fw_play_opt_get4,         0x3014960e
FW_THUMB_FN fw_play_opt_eq_on,        0x30149682
FW_THUMB_FN fw_play_opt_speed,        0x30149866

/* ---- Recording (AudRec / AudEnc) ---- */
FW_THUMB_FN AudRec_Start,             0x30033330
FW_THUMB_FN AudRec_Stop,              0x30033468
FW_THUMB_FN AudRec_Pause,             0x30033554
FW_THUMB_FN AudRec_Resume,            0x3003358c
FW_THUMB_FN fw_get_user_rec_format,   0x301595f0
FW_THUMB_FN fw_get_rec_wav_cfg,       0x3015961a
FW_THUMB_FN fw_get_rec_wma_cfg,       0x30159644
FW_THUMB_FN fw_get_rec_mp3_cfg,       0x3015967a

/* ---- Voice Guidance TTS (TTSCNT / Nuance Vocalizer) ---- */
FW_THUMB_FN fw_voice_guide_or_beep,   0x3021d2ea
FW_THUMB_FN TTS_SpeakGuideID,         0x30212f6e
FW_THUMB_FN TTS_SpeakUTF16,           0x30212fca
FW_THUMB_FN TTS_SpeakUTF16_Alt,       0x3021305c
FW_THUMB_FN TTS_SpeakUTF16_Force,     0x30213220
FW_THUMB_FN TTS_Stop,                 0x302133f8
FW_THUMB_FN fw_audio_stop_notify,     0x3013545a
FW_THUMB_FN fw_tts_wait_busy_flag,    0x30159da0
FW_THUMB_FN fw_get_headphone_flag,    0x301313d0
FW_THUMB_FN fw_tts_get_vol_level,     0x301581f8
FW_THUMB_FN fw_tts_vol_from_level,    0x301599f0
FW_THUMB_FN fw_tts_get_speed,         0x301581c8
FW_THUMB_FN fw_codec_set_dac_vol,     0x301605a8
FW_THUMB_FN fw_tts_syscnt_release,    0x3015a22c

/* ---- Key Scanner Stage-ID Hook Trampoline (FUN_301a9ea2 @ 0x301a9eb2) ----
 * Replaces the 12-byte Thumb-1 sequence:
 *   0x301a9eb2: mov r0, r5; eors r0, r4; mov r7, r0; ands r7, r4; bl FUN_3021cd48
 * Calls C helper fmode_key_poll_stage_id() (returning 10 for Folder Mode playback so
 * LEFT/RIGHT taps defer until release and holds emit 0x11/0x12), then resumes at 0x301a9ebe.
 * Stack remains 8-byte aligned (FUN_301a9ea2 pushes 6 regs; we push 4 regs).
 */
    .section .text.hook_key_poll_get_stage, "ax", %progbits
    .arm
    .align 2
    .global hook_key_poll_get_stage
    .type hook_key_poll_get_stage, %function
hook_key_poll_get_stage:
    eor r7, r5, r4
    and r7, r7, r4
    push {r1-r3, lr}
    bl fmode_key_poll_stage_id
    pop {r1-r3, lr}
    ldr pc, [pc, #-4]
    .word 0x301a9ebf
