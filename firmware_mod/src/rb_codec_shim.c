/* Rockbox struct codec_api + codeclib shim for Olympus DM-5 freestanding overlay.
 * Compiled with -Ifirmware_mod/include/rb_compat and Rockbox lib/rbcodec headers.
 */
#include "rb_player.h"
#include "codeclib.h"

/* Global codec_api pointer expected by all Rockbox codecs & codeclib */
struct codec_api *ci = NULL;

/* Internal hooks provided by rb_player.c */
extern int  rb_player_emit_pcm(const void *ch1, const void *ch2, int count);
extern void rb_player_configure(int setting, intptr_t value);
extern long rb_player_get_command(intptr_t *param);
extern void rb_player_seek_complete(void);
extern void rb_player_set_elapsed(unsigned long ms);

/* Static shim state in overlay .bss */
static struct codec_api  g_ci_inst;
static struct mp3entry   g_id3_inst;
static void             *g_file_fp = NULL;
static uint8_t          *g_file_buf = NULL;
static size_t            g_file_buf_cap = 0;
static uint32_t          g_buf_file_off = 0;
static size_t            g_buf_valid = 0;

static uint8_t          *g_codec_mem = NULL;
static size_t            g_codec_mem_cap = 0;
static size_t            g_codec_mem_ptr = 0;

/* ---- codeclib bump allocator (replaces Rockbox codecs/lib/codeclib.c) ---- */
int codec_init(void) {
    g_codec_mem_ptr = 0;
    return (g_codec_mem != NULL && g_codec_mem_cap > 0) ? 0 : -1;
}

void codec_set_replaygain(const struct mp3entry *id3) {
    (void)id3;
}

void *codec_malloc(size_t size) {
    if (!g_codec_mem) return NULL;
    size_t aligned = (size + 15u) & ~(size_t)15u;
    if (g_codec_mem_ptr + aligned > g_codec_mem_cap) {
        return NULL;
    }
    void *p = g_codec_mem + g_codec_mem_ptr;
    g_codec_mem_ptr += aligned;
    return p;
}

void *codec_malloc_spare(size_t *size) {
    if (!g_codec_mem || g_codec_mem_ptr >= g_codec_mem_cap) {
        if (size) *size = 0;
        return NULL;
    }
    if (size) *size = g_codec_mem_cap - g_codec_mem_ptr;
    return g_codec_mem + g_codec_mem_ptr;
}

void *codec_calloc(size_t nmemb, size_t size) {
    size_t total = nmemb * size;
    void *p = codec_malloc(total);
    if (p) dm5_memset(p, 0, total);
    return p;
}

void codec_free(void *ptr) {
    (void)ptr;
}

void *codec_realloc(void *ptr, size_t size) {
    void *p = codec_malloc(size);
    if (p && ptr) {
        dm5_memcpy(p, ptr, size);
    }
    return p;
}

size_t codec_strlen(const char *s) {
    return dm5_strlen(s);
}

int find_first_set_bit(uint32_t value) {
    if (value == 0u) return 32;
    return __builtin_ctz(value);
}

/* ---- TLSF shim for libtremor/libopus (backed by firmware_malloc/free + leak-proof pool list) ---- */
typedef struct RbTlsfHdr {
    struct RbTlsfHdr *prev;
    struct RbTlsfHdr *next;
    size_t size;
    size_t magic;
} RbTlsfHdr;

static RbTlsfHdr *g_tlsf_head = NULL;

static void tlsf_unlink(RbTlsfHdr *h) {
    if (h->prev) h->prev->next = h->next;
    else if (g_tlsf_head == h) g_tlsf_head = h->next;
    if (h->next) h->next->prev = h->prev;
    h->prev = NULL;
    h->next = NULL;
}

static void tlsf_free_all(void) {
    RbTlsfHdr *cur = g_tlsf_head;
    g_tlsf_head = NULL;
    while (cur) {
        RbTlsfHdr *nxt = cur->next;
        cur->magic = 0;
        cur->prev = NULL;
        cur->next = NULL;
        firmware_free(cur);
        cur = nxt;
    }
}

void rb_tlsf_init_pool(size_t sz, void *mem) {
    (void)sz;
    (void)mem;
    tlsf_free_all();
}

void *rb_tlsf_malloc(size_t sz) {
    if (sz == 0) sz = 1;
    RbTlsfHdr *h = (RbTlsfHdr *)firmware_malloc(sizeof(RbTlsfHdr) + sz);
    if (!h) return NULL;
    h->size  = sz;
    h->magic = 0x544C5346u;
    h->prev  = NULL;
    h->next  = g_tlsf_head;
    if (g_tlsf_head) g_tlsf_head->prev = h;
    g_tlsf_head = h;
    return (void *)(h + 1);
}

void *rb_tlsf_calloc(size_t n, size_t sz) {
    size_t total = n * sz;
    void *p = rb_tlsf_malloc(total);
    if (p) dm5_memset(p, 0, total);
    return p;
}

void rb_tlsf_free(void *p);

void *rb_tlsf_realloc(void *p, size_t sz) {
    if (!p) return rb_tlsf_malloc(sz);
    if (sz == 0) {
        rb_tlsf_free(p);
        return NULL;
    }
    RbTlsfHdr *old_h = ((RbTlsfHdr *)p) - 1;
    void *np = rb_tlsf_malloc(sz);
    if (!np) return NULL;
    size_t copy_n = (old_h->size < sz) ? old_h->size : sz;
    dm5_memcpy(np, p, copy_n);
    rb_tlsf_free(p);
    return np;
}

void rb_tlsf_destroy(void *mem) {
    (void)mem;
    tlsf_free_all();
}

void rb_tlsf_free(void *p) {
    if (!p) return;
    RbTlsfHdr *h = ((RbTlsfHdr *)p) - 1;
    if (h->magic == 0x544C5346u) {
        tlsf_unlink(h);
        h->magic = 0;
        firmware_free(h);
    }
}

/* Stubs for MP3-inside-ASF container referenced by mpa.c (WMA stays on DSP) */
int asf_read_packet(uint8_t **audiobuf, int *audiobufsize, int *packetlength, void *wfx);
int asf_get_timestamp(int *duration);
int asf_seek(int ms, void *wfx);

int asf_read_packet(uint8_t **audiobuf, int *audiobufsize, int *packetlength, void *wfx) {
    (void)audiobuf; (void)audiobufsize; (void)packetlength; (void)wfx;
    return -1;
}

int asf_get_timestamp(int *duration) {
    if (duration) *duration = 0;
    return 0;
}

int asf_seek(int ms, void *wfx) {
    (void)ms; (void)wfx;
    return -1;
}

/* ---- Buffered file I/O backing struct codec_api ---- */
static void shim_refill_at(uint32_t pos) {
    if (!g_file_fp || !g_file_buf || pos >= (uint32_t)g_ci_inst.filesize) {
        g_buf_file_off = pos;
        g_buf_valid = 0;
        return;
    }

    /* Keep any already-buffered tail starting at pos */
    if (pos >= g_buf_file_off && pos < g_buf_file_off + (uint32_t)g_buf_valid) {
        size_t skip = (size_t)(pos - g_buf_file_off);
        size_t keep = g_buf_valid - skip;
        if (skip > 0 && keep > 0) {
            memmove(g_file_buf, g_file_buf + skip, keep);
        }
        g_buf_file_off = pos;
        g_buf_valid = keep;
    } else {
        g_buf_file_off = pos;
        g_buf_valid = 0;
        firmware_fseek(g_file_fp, (long)pos, DM5_SEEK_SET);
    }

    /* Top up remaining buffer space from file */
    uint32_t file_rem = (uint32_t)g_ci_inst.filesize - (g_buf_file_off + (uint32_t)g_buf_valid);
    size_t space = g_file_buf_cap - g_buf_valid;
    if (space > file_rem) space = file_rem;
    if (space > 0) {
        size_t got = firmware_fread(g_file_buf + g_buf_valid, 1, space, g_file_fp);
        g_buf_valid += got;
    }
}

static void *shim_codec_get_buffer(size_t *size) {
    if (size) *size = g_codec_mem_cap;
    return g_codec_mem;
}

static size_t shim_read_filebuf(void *ptr, size_t size) {
    if (!ptr || size == 0 || !g_file_fp) return 0;
    uint32_t pos = (uint32_t)g_ci_inst.curpos;
    uint32_t fsz = (uint32_t)g_ci_inst.filesize;
    if (pos >= fsz) return 0;
    if (size > fsz - pos) size = fsz - pos;

    uint8_t *dst = (uint8_t *)ptr;
    size_t total = 0;
    while (total < size) {
        if (pos < g_buf_file_off || pos >= g_buf_file_off + (uint32_t)g_buf_valid) {
            shim_refill_at(pos);
            if (g_buf_valid == 0) break;
        }
        size_t off_in_buf = (size_t)(pos - g_buf_file_off);
        size_t avail = g_buf_valid - off_in_buf;
        size_t chunk = size - total;
        if (chunk > avail) chunk = avail;
        dm5_memcpy(dst + total, g_file_buf + off_in_buf, chunk);
        total += chunk;
        pos += (uint32_t)chunk;
    }
    g_ci_inst.curpos = (off_t)pos;
    return total;
}

static void *shim_request_buffer(size_t *realsize, size_t reqsize) {
    uint32_t pos = (uint32_t)g_ci_inst.curpos;
    uint32_t fsz = (uint32_t)g_ci_inst.filesize;
    if (!g_file_fp || !g_file_buf || pos >= fsz) {
        if (realsize) *realsize = 0;
        return NULL;
    }
    if (reqsize == 0) reqsize = 1;
    if (reqsize > g_file_buf_cap) reqsize = g_file_buf_cap;
    uint32_t f_rem = fsz - pos;
    if (reqsize > f_rem) reqsize = f_rem;

    if (pos < g_buf_file_off || pos + reqsize > g_buf_file_off + (uint32_t)g_buf_valid) {
        shim_refill_at(pos);
    }

    size_t off_in_buf = (size_t)(pos - g_buf_file_off);
    size_t avail = (g_buf_valid > off_in_buf) ? (g_buf_valid - off_in_buf) : 0;
    if (avail > reqsize) avail = reqsize;
    if (realsize) *realsize = avail;
    return (avail > 0) ? (g_file_buf + off_in_buf) : NULL;
}

static void shim_advance_buffer(size_t amount) {
    uint32_t pos = (uint32_t)g_ci_inst.curpos + (uint32_t)amount;
    if (pos > (uint32_t)g_ci_inst.filesize) pos = (uint32_t)g_ci_inst.filesize;
    g_ci_inst.curpos = (off_t)pos;
}

static bool shim_seek_buffer(size_t newpos) {
    if (newpos > (size_t)g_ci_inst.filesize) {
        return false;
    }
    g_ci_inst.curpos = (off_t)newpos;
    if (newpos < (size_t)g_buf_file_off || newpos >= (size_t)g_buf_file_off + g_buf_valid) {
        g_buf_file_off = (uint32_t)newpos;
        g_buf_valid = 0;
        if (g_file_fp) {
            firmware_fseek(g_file_fp, (long)newpos, DM5_SEEK_SET);
        }
    }
    return true;
}

static void shim_set_offset(size_t value) {
    g_id3_inst.offset = value;
}

static void shim_strip_filesize(off_t value) {
    if (value >= 0 && value < g_ci_inst.filesize) {
        g_ci_inst.filesize = value;
    }
}

static bool shim_loop_track(void) {
    return false;
}

static unsigned shim_sleep(unsigned ticks) {
    tk_dly_tsk((int)(ticks * 10u));
    return 0;
}

static void shim_yield(void) {
    /* Let higher/equal priority tasks run if needed without adding latency */
}

static void shim_nop_cache(void) {}

static void shim_pcmbuf_insert(const void *ch1, const void *ch2, int count) {
    if (count > 0) {
        rb_player_emit_pcm(ch1, ch2, count);
    }
}

static void shim_set_elapsed(unsigned long ms) {
    g_id3_inst.elapsed = ms;
    rb_player_set_elapsed(ms);
}

static void shim_panicf(const char *msg, ...) {
    (void)msg;
}

/* Initialize global codec_api & mp3entry for a new track */
void rb_shim_bind(void *fp, const RbTrackMeta *meta,
                  uint8_t *file_buf, size_t file_buf_cap,
                  uint8_t *codec_mem, size_t codec_mem_cap,
                  uint32_t start_pos_ms) {
    g_file_fp = fp;
    g_file_buf = file_buf;
    g_file_buf_cap = file_buf_cap;
    g_buf_file_off = 0;
    g_buf_valid = 0;

    g_codec_mem = codec_mem;
    g_codec_mem_cap = codec_mem_cap;
    g_codec_mem_ptr = 0;

    dm5_memset(&g_id3_inst, 0, sizeof(g_id3_inst));
    switch (meta->codec_id) {
    case RB_CODEC_WAV:     g_id3_inst.codectype = AFMT_PCM_WAV;    break;
    case RB_CODEC_AIFF:    g_id3_inst.codectype = AFMT_AIFF;       break;
    case RB_CODEC_FLAC:    g_id3_inst.codectype = AFMT_FLAC;       break;
    case RB_CODEC_VORBIS:  g_id3_inst.codectype = AFMT_OGG_VORBIS; break;
    case RB_CODEC_OPUS:    g_id3_inst.codectype = AFMT_OPUS;       break;
    case RB_CODEC_AAC_M4A: g_id3_inst.codectype = AFMT_MP4_AAC;    break;
    case RB_CODEC_AAC_RAW: g_id3_inst.codectype = AFMT_AAC_BSF;    break;
    case RB_CODEC_ALAC:    g_id3_inst.codectype = AFMT_MP4_ALAC;   break;
    case RB_CODEC_WAVPACK: g_id3_inst.codectype = AFMT_WAVPACK;    break;
    case RB_CODEC_MPA:
        g_id3_inst.codectype = (meta->layer == 0) ? AFMT_MPA_L1 :
                               (meta->layer == 1) ? AFMT_MPA_L2 : AFMT_MPA_L3;
        break;
    default:               g_id3_inst.codectype = AFMT_UNKNOWN;    break;
    }
    g_id3_inst.filesize           = (meta->codec_id == RB_CODEC_MPA && meta->filesize > meta->first_frame_offset)
                                        ? (meta->filesize - meta->first_frame_offset)
                                        : meta->filesize;
    g_id3_inst.length             = meta->length_ms;
    g_id3_inst.samples            = meta->samples_total;
    g_id3_inst.frequency          = meta->frequency ? meta->frequency : 44100u;
    g_id3_inst.bitrate            = meta->bitrate_kbps ? meta->bitrate_kbps : 128u;
    g_id3_inst.first_frame_offset = meta->first_frame_offset;
    g_id3_inst.layer              = meta->layer;
    g_id3_inst.vbr                = meta->vbr != 0;
    g_id3_inst.elapsed            = start_pos_ms;
    g_id3_inst.offset             = 0;

    dm5_memset(&g_ci_inst, 0, sizeof(g_ci_inst));
    g_ci_inst.filesize              = (off_t)meta->filesize;
    g_ci_inst.curpos                = 0;
    g_ci_inst.id3                   = &g_id3_inst;
    g_ci_inst.codec_get_buffer      = shim_codec_get_buffer;
    g_ci_inst.pcmbuf_insert         = shim_pcmbuf_insert;
    g_ci_inst.set_elapsed           = shim_set_elapsed;
    g_ci_inst.read_filebuf          = shim_read_filebuf;
    g_ci_inst.request_buffer        = shim_request_buffer;
    g_ci_inst.advance_buffer        = shim_advance_buffer;
    g_ci_inst.seek_buffer           = shim_seek_buffer;
    g_ci_inst.seek_complete         = rb_player_seek_complete;
    g_ci_inst.set_offset            = shim_set_offset;
    g_ci_inst.configure             = rb_player_configure;
    g_ci_inst.get_command           = rb_player_get_command;
    g_ci_inst.loop_track            = shim_loop_track;
    g_ci_inst.strip_filesize        = shim_strip_filesize;
    g_ci_inst.sleep                 = shim_sleep;
    g_ci_inst.yield                 = shim_yield;
    g_ci_inst.commit_dcache         = shim_nop_cache;
    g_ci_inst.commit_discard_dcache = shim_nop_cache;
    g_ci_inst.commit_discard_idcache= shim_nop_cache;
    g_ci_inst.strcpy                = strcpy;
    g_ci_inst.strlen                = strlen;
    g_ci_inst.strcmp                = strcmp;
    g_ci_inst.strcat                = strcat;
    g_ci_inst.memset                = memset;
    g_ci_inst.memcpy                = memcpy;
    g_ci_inst.memmove               = memmove;
    g_ci_inst.memcmp                = memcmp;
    g_ci_inst.memchr                = memchr;
    g_ci_inst.qsort                 = qsort;
    g_ci_inst.panicf                = shim_panicf;

    ci = &g_ci_inst;
}

void rb_shim_unbind(void) {
    tlsf_free_all();
    g_file_fp = NULL;
    g_file_buf = NULL;
    g_file_buf_cap = 0;
    g_buf_valid = 0;
    g_codec_mem = NULL;
    g_codec_mem_cap = 0;
    g_codec_mem_ptr = 0;
    ci = NULL;
}
