#include "folder_mode.h"

static uint16_t g_tts_buf[260];

/* Safe stop-and-wait mirroring stock FUN_3013dfd4.
 * ONLY use before taking audio/codec ownership (playback or recording start).
 * NEVER call TTS_Stop() immediately before TTS_SpeakUTF16(): the stock TTS
 * broker task (FUN_30159dc6) automatically aborts in-flight speech when a new
 * utterance arrives, whereas back-to-back opcode-7 + opcode-2 strands opcode-2
 * and can exhaust the 6-block cancel MPF (0x30da8db4) into a TMO_FEVR hang.
 */
void fmode_tts_stop(void) {
    if ((fw_get_audio_status() & 0x10u) != 0) {
        TTS_Stop();
        for (int i = 0; i < 30 && (fw_get_audio_status() & 0x10u) != 0; i++) {
            tk_dly_tsk(50);
        }
    }
}

void fmode_tts_speak_utf16(const uint16_t *text_w) {
    if (!fw_is_voice_guide_on() || !text_w || text_w[0] == 0) {
        return;
    }
    size_t len = dm5_utf16_len(text_w);
    if (len > 250) len = 250;
    fmode_tts_mark_enqueue();
    TTS_SpeakUTF16(text_w, (int)len);
}

void fmode_tts_speak_ascii(const char *text) {
    if (!fw_is_voice_guide_on() || !text || text[0] == '\0') {
        return;
    }
    size_t len = dm5_ascii_to_utf16(g_tts_buf, 256, text);
    if (len == 0) return;
    fmode_tts_mark_enqueue();
    TTS_SpeakUTF16(g_tts_buf, (int)len);
}

void fmode_tts_speak_prefix_utf16(const char *prefix_ascii, const uint16_t *name_w) {
    if (!fw_is_voice_guide_on()) {
        return;
    }
    g_tts_buf[0] = 0;
    if (prefix_ascii && prefix_ascii[0]) {
        dm5_utf16_append_ascii(g_tts_buf, 256, prefix_ascii);
    }
    if (name_w && name_w[0]) {
        dm5_utf16_append(g_tts_buf, 256, name_w);
    }
    size_t len = dm5_utf16_len(g_tts_buf);
    if (len == 0) return;
    fmode_tts_mark_enqueue();
    TTS_SpeakUTF16(g_tts_buf, (int)len);
}
