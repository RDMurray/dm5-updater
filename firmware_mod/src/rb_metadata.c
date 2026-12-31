#include "rb_player.h"

/* Static scratch buffer in overlay .bss for header probing (zero stack pressure!) */
static uint8_t  g_probe_buf[8192];
static uint16_t g_probe_path_w[FMODE_MAX_PATH];

static uint16_t rd_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t rd_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t rd_u16_be(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}
static uint32_t rd_u32_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static int match4(const uint8_t *p, const char *s) {
    return p[0] == (uint8_t)s[0] && p[1] == (uint8_t)s[1] &&
           p[2] == (uint8_t)s[2] && p[3] == (uint8_t)s[3];
}

const char *rb_codec_name(RbCodecId id) {
    switch (id) {
    case RB_CODEC_WAV:     return "WAV";
    case RB_CODEC_AIFF:    return "AIFF";
    case RB_CODEC_FLAC:    return "FLAC";
    case RB_CODEC_VORBIS:  return "Ogg Vorbis";
    case RB_CODEC_OPUS:    return "Opus";
    case RB_CODEC_AAC_M4A: return "AAC";
    case RB_CODEC_AAC_RAW: return "AAC";
    case RB_CODEC_ALAC:    return "ALAC";
    case RB_CODEC_WAVPACK: return "WavPack";
    case RB_CODEC_MPA:     return "MP3";
    default:               return "Audio";
    }
}

/* Convert 80-bit IEEE 754 extended big-endian float (used in AIFF COMM chunk) to integer Hz */
static uint32_t aiff_ext80_to_u32(const uint8_t *b) {
    int exp = (((int)(b[0] & 0x7Fu) << 8) | (int)b[1]) - 16383;
    uint32_t hi = rd_u32_be(b + 2);
    if (exp < 0 || exp > 31) return 44100u;
    return hi >> (31 - exp);
}

static int probe_wav(const uint8_t *buf, size_t n, RbTrackMeta *m) {
    if (n < 44 || !match4(buf, "RIFF") || !match4(buf + 8, "WAVE")) return -1;
    m->codec_id = RB_CODEC_WAV;
    size_t pos = 12;
    uint32_t byte_rate = 0, data_bytes = 0;
    while (pos + 8 <= n) {
        uint32_t csz = rd_u32_le(buf + pos + 4);
        if (match4(buf + pos, "fmt ") && pos + 8 + 16 <= n) {
            const uint8_t *f = buf + pos + 8;
            m->channels        = rd_u16_le(f + 2);
            m->frequency       = rd_u32_le(f + 4);
            byte_rate          = rd_u32_le(f + 8);
            m->bits_per_sample = rd_u16_le(f + 14);
            if (rd_u16_le(f) == 0xFFFEu && csz >= 40 && pos + 8 + 40 <= n) {
                uint16_t valid_bits = rd_u16_le(f + 18);
                if (valid_bits) m->bits_per_sample = valid_bits;
            }
        } else if (match4(buf + pos, "data")) {
            data_bytes = csz;
            m->first_frame_offset = (uint32_t)(pos + 8);
            break;
        }
        size_t step = 8u + csz + (csz & 1u);
        if (step < 8u || pos + step > n) break;
        pos += step;
    }
    if (m->frequency == 0u) return -1;
    if (byte_rate > 0u) {
        m->bitrate_kbps = (byte_rate * 8u) / 1000u;
        uint32_t eff_bytes = data_bytes ? data_bytes : m->filesize;
        m->length_ms = (uint32_t)dm5_udiv64((uint64_t)eff_bytes * 1000ull, (uint64_t)byte_rate);
    }
    return 0;
}

static int probe_aiff(const uint8_t *buf, size_t n, RbTrackMeta *m) {
    if (n < 40 || !match4(buf, "FORM") || (!match4(buf + 8, "AIFF") && !match4(buf + 8, "AIFC"))) {
        return -1;
    }
    m->codec_id = RB_CODEC_AIFF;
    size_t pos = 12;
    while (pos + 8 <= n) {
        uint32_t csz = rd_u32_be(buf + pos + 4);
        if (match4(buf + pos, "COMM") && pos + 8 + 18 <= n) {
            const uint8_t *c = buf + pos + 8;
            m->channels        = rd_u16_be(c + 0);
            m->samples_total   = rd_u32_be(c + 2);
            m->bits_per_sample = rd_u16_be(c + 6);
            m->frequency       = aiff_ext80_to_u32(c + 8);
            if (m->frequency > 0u && m->samples_total > 0u) {
                m->length_ms = (uint32_t)dm5_udiv64((uint64_t)m->samples_total * 1000ull, (uint64_t)m->frequency);
            }
            return 0;
        }
        size_t step = 8u + csz + (csz & 1u);
        if (step < 8u || pos + step > n) break;
        pos += step;
    }
    return (m->frequency > 0u) ? 0 : -1;
}

static int probe_flac(const uint8_t *buf, size_t n, RbTrackMeta *m) {
    size_t off = 0;
    /* Skip optional ID3v2 header */
    if (n >= 10 && buf[0] == 'I' && buf[1] == 'D' && buf[2] == '3') {
        uint32_t id3_sz = ((uint32_t)(buf[6] & 0x7Fu) << 21) |
                          ((uint32_t)(buf[7] & 0x7Fu) << 14) |
                          ((uint32_t)(buf[8] & 0x7Fu) << 7)  |
                          (uint32_t)(buf[9] & 0x7Fu);
        off = 10u + id3_sz;
    }
    if (off + 42 > n || !match4(buf + off, "fLaC")) return -1;
    /* STREAMINFO block header at off+4, payload at off+8 (34 bytes) */
    if ((buf[off + 4] & 0x7Fu) != 0u) return -1;
    const uint8_t *si = buf + off + 8;
    uint32_t sr = ((uint32_t)si[10] << 12) | ((uint32_t)si[11] << 4) | ((uint32_t)si[12] >> 4);
    uint32_t ch = ((uint32_t)(si[12] >> 1) & 7u) + 1u;
    uint32_t bps = ((((uint32_t)si[12] & 1u) << 4) | ((uint32_t)si[13] >> 4)) + 1u;
    uint64_t total_samples = ((uint64_t)(si[13] & 0x0Fu) << 32) | (uint64_t)rd_u32_be(si + 14);
    if (sr == 0u) return -1;

    m->codec_id           = RB_CODEC_FLAC;
    m->first_frame_offset = (uint32_t)off;
    m->frequency          = sr;
    m->channels        = ch;
    m->bits_per_sample = bps;
    m->samples_total   = (uint32_t)(total_samples > 0xFFFFFFFFull ? 0xFFFFFFFFu : total_samples);
    if (total_samples > 0u) {
        m->length_ms = (uint32_t)dm5_udiv64(total_samples * 1000ull, (uint64_t)sr);
    }
    if (m->length_ms > 0u) {
        m->bitrate_kbps = (uint32_t)dm5_udiv64((uint64_t)m->filesize * 8ull, (uint64_t)m->length_ms);
    }
    return 0;
}

static int probe_ogg(const uint8_t *buf, size_t n, RbTrackMeta *m) {
    if (n < 58 || !match4(buf, "OggS")) return -1;
    uint8_t nsegs = buf[26];
    size_t pay = 27u + (size_t)nsegs;
    if (pay + 20 > n) return -1;

    if (pay + 30 <= n && buf[pay] == 1 && match4(buf + pay + 1, "vorb") && buf[pay + 5] == 'i' && buf[pay + 6] == 's') {
        m->codec_id     = RB_CODEC_VORBIS;
        m->channels     = buf[pay + 11];
        m->frequency    = rd_u32_le(buf + pay + 12);
        uint32_t br_nom = rd_u32_le(buf + pay + 20);
        m->bitrate_kbps = br_nom / 1000u;
        m->bits_per_sample = 16;
        if (m->bitrate_kbps > 0u) {
            m->length_ms = (uint32_t)dm5_udiv64((uint64_t)m->filesize * 8ull, (uint64_t)m->bitrate_kbps);
        }
        return (m->frequency > 0u) ? 0 : -1;
    }
    if (pay + 19 <= n && match4(buf + pay, "Opus") && match4(buf + pay + 4, "Head")) {
        m->codec_id        = RB_CODEC_OPUS;
        m->channels        = buf[pay + 9];
        m->frequency       = 48000u; /* Opus always decodes at 48 kHz */
        m->bits_per_sample = 16;
        m->bitrate_kbps    = 96;
        return 0;
    }
    return -1;
}

static int probe_wavpack(const uint8_t *buf, size_t n, RbTrackMeta *m) {
    static const uint32_t k_wv_rates[15] = {
        6000, 8000, 9600, 11025, 12000, 16000, 22050, 24000,
        32000, 44100, 48000, 64000, 88200, 96000, 192000
    };
    if (n < 32 || !match4(buf, "wvpk")) return -1;
    uint32_t total_samples = rd_u32_le(buf + 12);
    uint32_t flags         = rd_u32_le(buf + 24);
    uint32_t sr_idx        = (flags >> 23) & 0x0Fu;
    uint32_t sr            = (sr_idx < 15u) ? k_wv_rates[sr_idx] : 44100u;
    uint32_t bps           = ((flags & 3u) + 1u) * 8u;
    uint32_t ch            = (flags & 4u) ? 1u : 2u;

    m->codec_id        = RB_CODEC_WAVPACK;
    m->frequency       = sr;
    m->channels        = ch;
    m->bits_per_sample = bps;
    m->samples_total   = total_samples;
    if (total_samples > 0u && total_samples != 0xFFFFFFFFu && sr > 0u) {
        m->length_ms = (uint32_t)dm5_udiv64((uint64_t)total_samples * 1000ull, (uint64_t)sr);
    }
    return 0;
}

static int probe_adts_aac(const uint8_t *buf, size_t n, RbTrackMeta *m) {
    static const uint32_t k_aac_rates[13] = {
        96000, 88200, 64000, 48000, 44100, 32000, 24000,
        22050, 16000, 12000, 11025, 8000, 7350
    };
    size_t off = 0;
    if (n >= 10 && buf[0] == 'I' && buf[1] == 'D' && buf[2] == '3') {
        uint32_t id3_sz = ((uint32_t)(buf[6] & 0x7Fu) << 21) |
                          ((uint32_t)(buf[7] & 0x7Fu) << 14) |
                          ((uint32_t)(buf[8] & 0x7Fu) << 7)  |
                          (uint32_t)(buf[9] & 0x7Fu);
        off = 10u + id3_sz;
    }
    for (size_t i = off; i + 7 <= n && i < off + 1024; i++) {
        if (buf[i] == 0xFFu && (buf[i + 1] & 0xF6u) == 0xF0u) {
            uint32_t sr_idx = (buf[i + 2] >> 2) & 0x0Fu;
            uint32_t ch = (((uint32_t)buf[i + 2] & 1u) << 2) | ((uint32_t)buf[i + 3] >> 6);
            if (sr_idx < 13u) {
                uint32_t sr = k_aac_rates[sr_idx];
                uint32_t frame_len = (((uint32_t)buf[i + 3] & 3u) << 11) |
                                     ((uint32_t)buf[i + 4] << 3) |
                                     ((uint32_t)buf[i + 5] >> 5);
                uint32_t num_blocks = ((uint32_t)buf[i + 6] & 3u) + 1u;
                uint32_t br = 128u;
                if (frame_len >= 7u && frame_len < 8192u && sr > 0u) {
                    uint32_t est = (uint32_t)dm5_udiv64(
                        (uint64_t)frame_len * 8ull * (uint64_t)sr,
                        (uint64_t)(num_blocks * 1024u) * 1000ull);
                    if (est >= 16u && est <= 512u) {
                        br = est;
                    }
                }
                m->codec_id           = RB_CODEC_AAC_RAW;
                m->frequency          = sr;
                m->channels           = ch ? ch : 2u;
                m->bits_per_sample    = 16;
                m->first_frame_offset = (uint32_t)i;
                m->bitrate_kbps       = br;
                uint32_t data_len = (m->filesize > m->first_frame_offset)
                                        ? (m->filesize - m->first_frame_offset)
                                        : m->filesize;
                m->length_ms = (uint32_t)dm5_udiv64((uint64_t)data_len * 8ull, (uint64_t)br);
                return 0;
            }
        }
    }
    return -1;
}

/* Scan MP4/M4A box hierarchy (reading incrementally via fp) for 'alac' vs 'mp4a' and timescale/duration */
static int probe_m4a_boxes(void *fp, uint32_t filesize, RbTrackMeta *m) {
    uint8_t hdr[16];
    uint32_t pos = 0;
    int found_ftyp = 0;
    int found_codec = 0;

    firmware_fseek(fp, 0, DM5_SEEK_SET);
    if (firmware_fread(hdr, 1, 12, fp) < 12) return -1;
    if (match4(hdr + 4, "ftyp")) found_ftyp = 1;
    if (!found_ftyp) return -1;

    /* Locate 'moov' top-level atom and scan its payload for 'mdhd' and 'stsd' ('alac'/'mp4a') */
    pos = 0;
    while (pos + 8 <= filesize) {
        if (firmware_fseek(fp, (long)pos, DM5_SEEK_SET) != 0) break;
        if (firmware_fread(hdr, 1, 8, fp) < 8) break;
        uint32_t sz = rd_u32_be(hdr);
        if (sz == 0u) sz = filesize - pos;
        if (sz < 8u || pos + sz > filesize) break;

        if (match4(hdr + 4, "moov")) {
            uint32_t moov_end = pos + sz;
            uint32_t scan = pos + 8u;
            uint32_t overlap = 0u;
            while (scan < moov_end) {
                uint32_t to_read = moov_end - scan;
                if (to_read > sizeof(g_probe_buf) - overlap) {
                    to_read = (uint32_t)sizeof(g_probe_buf) - overlap;
                }
                if (firmware_fseek(fp, (long)scan, DM5_SEEK_SET) != 0) break;
                size_t got = firmware_fread(g_probe_buf + overlap, 1, to_read, fp);
                if (got == 0) break;
                size_t avail = overlap + got;
                for (size_t i = 0; i + 36 <= avail; i++) {
                    if (match4(g_probe_buf + i, "stsd") && i + 28 <= avail) {
                        /* stsd: +4 ver/flags, +8 count, +12 entry_sz, +16 fourcc */
                        const uint8_t *e = g_probe_buf + i + 12;
                        if (match4(e + 4, "alac")) {
                            m->codec_id = RB_CODEC_ALAC;
                            found_codec = 1;
                            if (i + 12 + 34 <= avail) {
                                m->channels = rd_u16_be(e + 24);
                                m->bits_per_sample = rd_u16_be(e + 26);
                                m->frequency = rd_u16_be(e + 32);
                            }
                        } else if (match4(e + 4, "mp4a")) {
                            m->codec_id = RB_CODEC_AAC_M4A;
                            found_codec = 1;
                            if (i + 12 + 34 <= avail) {
                                m->channels = rd_u16_be(e + 24);
                                m->bits_per_sample = rd_u16_be(e + 26);
                                m->frequency = rd_u16_be(e + 32);
                            }
                        }
                    } else if (match4(g_probe_buf + i, "mdhd") && i + 24 <= avail) {
                        uint8_t ver = g_probe_buf[i + 4];
                        if (ver == 0 && i + 24 <= avail) {
                            uint32_t ts = rd_u32_be(g_probe_buf + i + 16);
                            uint32_t dur = rd_u32_be(g_probe_buf + i + 20);
                            if (ts >= 8000u && ts <= 192000u) {
                                m->frequency = ts;
                                if (dur > 0u) {
                                    m->length_ms = (uint32_t)dm5_udiv64((uint64_t)dur * 1000ull, (uint64_t)ts);
                                }
                            }
                        } else if (ver == 1 && i + 36 <= avail) {
                            uint32_t ts = rd_u32_be(g_probe_buf + i + 24);
                            uint64_t dur = ((uint64_t)rd_u32_be(g_probe_buf + i + 28) << 32) |
                                           (uint64_t)rd_u32_be(g_probe_buf + i + 32);
                            if (ts >= 8000u && ts <= 192000u) {
                                m->frequency = ts;
                                if (dur > 0u) {
                                    m->length_ms = (uint32_t)dm5_udiv64(dur * 1000ull, (uint64_t)ts);
                                }
                            }
                        }
                    }
                }
                scan += (uint32_t)got;
                if (avail >= 40) {
                    dm5_memcpy(g_probe_buf, g_probe_buf + avail - 40, 40);
                    overlap = 40;
                } else {
                    overlap = 0;
                }
            }
            break;
        }
        pos += sz;
    }

    if (!found_codec) {
        m->codec_id = RB_CODEC_AAC_M4A;
    }
    if (m->frequency == 0u) m->frequency = 44100u;
    if (m->channels == 0u) m->channels = 2u;
    if (m->bits_per_sample == 0u) m->bits_per_sample = 16u;
    return 0;
}

static int probe_mp3(void *fp, uint32_t filesize, RbTrackMeta *m) {
    static const uint32_t k_mp3_sr[4][3] = {
        { 11025, 12000,  8000 }, /* MPEG 2.5 (ver=0) */
        {     0,     0,     0 }, /* reserved */
        { 22050, 24000, 16000 }, /* MPEG 2   (ver=2) */
        { 44100, 48000, 32000 }, /* MPEG 1   (ver=3) */
    };
    static const uint16_t k_br_v1_l3[16] = {
        0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0
    };
    static const uint16_t k_br_v2_l3[16] = {
        0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0
    };

    uint32_t off = 0;
    firmware_fseek(fp, 0, DM5_SEEK_SET);
    size_t got = firmware_fread(g_probe_buf, 1, 10, fp);
    if (got >= 10 && g_probe_buf[0] == 'I' && g_probe_buf[1] == 'D' && g_probe_buf[2] == '3') {
        uint32_t id3_sz = ((uint32_t)(g_probe_buf[6] & 0x7Fu) << 21) |
                          ((uint32_t)(g_probe_buf[7] & 0x7Fu) << 14) |
                          ((uint32_t)(g_probe_buf[8] & 0x7Fu) << 7)  |
                          (uint32_t)(g_probe_buf[9] & 0x7Fu);
        off = 10u + id3_sz;
        if (g_probe_buf[5] & 0x10u) off += 10u; /* footer */
    }
    if (off >= filesize) off = 0;

    firmware_fseek(fp, (long)off, DM5_SEEK_SET);
    got = firmware_fread(g_probe_buf, 1, sizeof(g_probe_buf), fp);
    if (got < 4) return -1;

    for (size_t i = 0; i + 4 <= got; i++) {
        if (g_probe_buf[i] != 0xFFu || (g_probe_buf[i + 1] & 0xE0u) != 0xE0u) continue;
        uint32_t ver    = (g_probe_buf[i + 1] >> 3) & 3u;
        uint32_t layer  = (g_probe_buf[i + 1] >> 1) & 3u;
        uint32_t br_idx = (g_probe_buf[i + 2] >> 4) & 0x0Fu;
        uint32_t sr_idx = (g_probe_buf[i + 2] >> 2) & 3u;
        uint32_t cmode  = (g_probe_buf[i + 3] >> 6) & 3u;
        if (ver == 1u || layer == 0u || br_idx == 15u || sr_idx == 3u) continue;

        uint32_t sr = k_mp3_sr[ver][sr_idx];
        if (sr == 0u) continue;

        m->codec_id           = RB_CODEC_MPA;
        m->frequency          = sr;
        m->channels           = (cmode == 3u) ? 1u : 2u;
        m->bits_per_sample    = 16;
        m->layer              = (uint8_t)(3u - layer); /* 0=L1, 1=L2, 2=L3 */
        m->first_frame_offset = off + (uint32_t)i;
        uint32_t br = (ver == 3u) ? k_br_v1_l3[br_idx] : k_br_v2_l3[br_idx];
        m->bitrate_kbps       = br ? br : 128u;
        uint32_t data_len = (filesize > m->first_frame_offset) ? (filesize - m->first_frame_offset) : filesize;
        m->length_ms = (uint32_t)dm5_udiv64((uint64_t)data_len * 8ull, (uint64_t)m->bitrate_kbps);
        return 0;
    }
    return -1;
}

uint32_t rb_probe_mp3_samplerate(const uint16_t *utf16_path) {
    RbTrackMeta m;
    if (rb_probe_track(utf16_path, AUDIO_FMT_MP3, &m) == 0 && m.frequency > 0u) {
        return m.frequency;
    }
    return 44100u;
}

static int guid_eq(const uint8_t *a, const uint8_t *b) {
    for (int i = 0; i < 16; i++) {
        if (a[i] != b[i]) return 0;
    }
    return 1;
}

/* Parse ASF Header -> File Properties Object to extract WMA play duration in ms */
uint32_t rb_probe_wma_duration_ms(const uint16_t *utf16_path) {
    static const uint8_t k_asf_hdr_guid[16] = {
        0x30, 0x26, 0xB2, 0x75, 0x8E, 0x66, 0xCF, 0x11,
        0xA6, 0xD9, 0x00, 0xAA, 0x00, 0x62, 0xCE, 0x6C
    };
    static const uint8_t k_asf_file_prop_guid[16] = {
        0xA1, 0xDC, 0xAB, 0x8C, 0x47, 0xA9, 0xCF, 0x11,
        0x8E, 0xE4, 0x00, 0xC0, 0x0C, 0x20, 0x53, 0x65
    };
    if (!utf16_path || utf16_path[0] == 0) return 0u;

    dm5_utf16_copy(g_probe_path_w, FMODE_MAX_PATH, utf16_path);
    dm5_path_slashes_to_backslashes(g_probe_path_w);
    static const uint16_t mode_rb[] = { 'r', 'b', 0 };
    void *fp = firmware_wfopen(g_probe_path_w, mode_rb);
    if (!fp) return 0u;

    size_t n = firmware_fread(g_probe_buf, 1, sizeof(g_probe_buf), fp);
    firmware_fclose(fp);
    if (n < 30u || !guid_eq(g_probe_buf, k_asf_hdr_guid)) return 0u;

    size_t pos = 30u;
    while (pos + 24u <= n) {
        uint64_t obj_sz = (uint64_t)rd_u32_le(g_probe_buf + pos + 16u) |
                          ((uint64_t)rd_u32_le(g_probe_buf + pos + 20u) << 32);
        if (obj_sz < 24ull || obj_sz > (uint64_t)(n - pos)) break;
        if (guid_eq(g_probe_buf + pos, k_asf_file_prop_guid) && obj_sz >= 88ull) {
            uint64_t play_100ns = (uint64_t)rd_u32_le(g_probe_buf + pos + 64u) |
                                  ((uint64_t)rd_u32_le(g_probe_buf + pos + 68u) << 32);
            uint64_t preroll_ms = (uint64_t)rd_u32_le(g_probe_buf + pos + 80u) |
                                  ((uint64_t)rd_u32_le(g_probe_buf + pos + 84u) << 32);
            uint64_t dur_ms = dm5_udiv64(play_100ns, 10000ull);
            if (dur_ms > preroll_ms) dur_ms -= preroll_ms;
            return (dur_ms > 0xFFFFFFFFull) ? 0xFFFFFFFFu : (uint32_t)dur_ms;
        }
        pos += (size_t)obj_sz;
    }
    return 0u;
}

uint32_t rb_probe_audio_duration_ms(const uint16_t *utf16_path, AudioFmt hint_fmt) {
    if (!utf16_path || utf16_path[0] == 0) return 0u;
    if (hint_fmt == AUDIO_FMT_WMA) {
        return rb_probe_wma_duration_ms(utf16_path);
    }
    RbTrackMeta m;
    if (rb_probe_track(utf16_path, hint_fmt, &m) == 0) {
        return m.length_ms;
    }
    return 0u;
}

int rb_probe_track(const uint16_t *utf16_path, AudioFmt hint_fmt, RbTrackMeta *out) {
    if (!utf16_path || !out) return -1;
    dm5_memset(out, 0, sizeof(*out));

    dm5_utf16_copy(g_probe_path_w, FMODE_MAX_PATH, utf16_path);
    dm5_path_slashes_to_backslashes(g_probe_path_w);

    static const uint16_t mode_rb[] = { 'r', 'b', 0 };
    void *fp = firmware_wfopen(g_probe_path_w, mode_rb);
    if (!fp) return -1;

    /* Determine exact file size via fat_find_first_w (forward slashes) */
    static FatFindCtxW fctx;
    dm5_memset(&fctx, 0, sizeof(fctx));
    if (fat_find_first_w(utf16_path, 0x37, &fctx) == 0) {
        out->filesize = fctx.size;
        fat_find_close_w(&fctx);
    } else if (fat_find_first_w(g_probe_path_w, 0x37, &fctx) == 0) {
        out->filesize = fctx.size;
        fat_find_close_w(&fctx);
    }

    size_t head_n = firmware_fread(g_probe_buf, 1, sizeof(g_probe_buf), fp);
    int rc = -1;

    if (hint_fmt == AUDIO_FMT_WAV) {
        rc = probe_wav(g_probe_buf, head_n, out);
    } else if (hint_fmt == AUDIO_FMT_AIFF) {
        rc = probe_aiff(g_probe_buf, head_n, out);
    } else if (hint_fmt == AUDIO_FMT_FLAC) {
        rc = probe_flac(g_probe_buf, head_n, out);
    } else if (hint_fmt == AUDIO_FMT_OGG || hint_fmt == AUDIO_FMT_OPUS) {
        rc = probe_ogg(g_probe_buf, head_n, out);
    } else if (hint_fmt == AUDIO_FMT_WV) {
        rc = probe_wavpack(g_probe_buf, head_n, out);
    } else if (hint_fmt == AUDIO_FMT_M4A) {
        rc = probe_m4a_boxes(fp, out->filesize, out);
        if (rc != 0) {
            rc = probe_adts_aac(g_probe_buf, head_n, out);
        }
    } else if (hint_fmt == AUDIO_FMT_MP3) {
        rc = probe_mp3(fp, out->filesize, out);
    }

    /* Fallback magic sniff if extension didn't match container */
    if (rc != 0) {
        if (probe_wav(g_probe_buf, head_n, out) == 0) rc = 0;
        else if (probe_flac(g_probe_buf, head_n, out) == 0) rc = 0;
        else if (probe_ogg(g_probe_buf, head_n, out) == 0) rc = 0;
        else if (probe_aiff(g_probe_buf, head_n, out) == 0) rc = 0;
        else if (probe_wavpack(g_probe_buf, head_n, out) == 0) rc = 0;
        else if (probe_m4a_boxes(fp, out->filesize, out) == 0) rc = 0;
        else if (probe_adts_aac(g_probe_buf, head_n, out) == 0) rc = 0;
        else if (probe_mp3(fp, out->filesize, out) == 0) rc = 0;
    }

    if (rc == 0 && (out->codec_id == RB_CODEC_VORBIS || out->codec_id == RB_CODEC_OPUS) && out->filesize >= 27u) {
        /* Scan the last 8 KiB for the final OggS page granulepos to get exact sample count & duration */
        uint32_t tail_off = (out->filesize > sizeof(g_probe_buf)) ? (out->filesize - (uint32_t)sizeof(g_probe_buf)) : 0u;
        if (firmware_fseek(fp, (long)tail_off, DM5_SEEK_SET) == 0) {
            size_t tail_n = firmware_fread(g_probe_buf, 1, sizeof(g_probe_buf), fp);
            for (size_t i = (tail_n >= 27u ? tail_n - 27u : 0u); ; i--) {
                if (i + 14u <= tail_n && match4(g_probe_buf + i, "OggS")) {
                    uint64_t gpos = (uint64_t)rd_u32_le(g_probe_buf + i + 6) |
                                    ((uint64_t)rd_u32_le(g_probe_buf + i + 10) << 32);
                    if (gpos != 0xFFFFFFFFFFFFFFFFull && gpos > 0ull) {
                        out->samples_total = (uint32_t)(gpos > 0xFFFFFFFFull ? 0xFFFFFFFFu : gpos);
                        if (out->frequency > 0u) {
                            out->length_ms = (uint32_t)dm5_udiv64(gpos * 1000ull, (uint64_t)out->frequency);
                        }
                        break;
                    }
                }
                if (i == 0) break;
            }
        }
    }

    firmware_fclose(fp);
    return rc;
}
