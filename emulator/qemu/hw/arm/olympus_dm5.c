/*
 * Olympus DM-5 (NEC / Renesas EMMA Mobile 1-D512, ARM1176JZF-S) Machine Model
 *
 * Runs unmodified Olympus DM-5 firmware (t2020_firm.bin v1.51 / v1.30).
 * Exposes:
 *   - serial0: EM1-D512 UART0 (8250_em, 0x50000000) -> DM-5 built-in debug shell
 *   - serial1: dm5-ctl JSON-lines control channel for dm5ctl CLI and dm5-ui
 *   - QMP & GDB server via standard QEMU options
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "cpu.h"
#include "hw/boards.h"
#include "hw/arm/boot.h"
#include "hw/loader.h"
#include "hw/qdev-properties.h"
#include "hw/sysbus.h"
#include "hw/irq.h"
#include "chardev/char-fe.h"
#include "sysemu/sysemu.h"
#include "sysemu/reset.h"
#include "sysemu/block-backend.h"
#include "sysemu/blockdev.h"
#include "exec/address-spaces.h"
#include "qemu/timer.h"
#include "qemu/log.h"
#include "qemu/base64.h"
#include <math.h>

#define DM5_SDRAM_BASE      0x30000000U
#define DM5_SDRAM_SIZE      (64 * 1024 * 1024)
#define DM5_SRAM_BASE       0xA0000000U
#define DM5_SRAM_SIZE       (128 * 1024)
#define DM5_FLASH_BASE      0x00000000U
#define DM5_FLASH_SIZE      (32 * 1024 * 1024)
#define DM5_EXT80_BASE      0x80000000U
#define DM5_EXT80_SIZE      (64 * 1024 * 1024)

#define DM5_LCD_WIDTH       240
#define DM5_LCD_HEIGHT      320
#define DM5_AUDIO_RING_SZ   (512 * 1024)
#define DM5_MMIO_LOG_CAP    4096
#define DM5_UART_RX_CAP     4096
#define DM5_DSP_MSG_Q_CAP   128
#define DM5_SRC_BUF_Q_CAP   16
#define DM5_KEY_MIN_HOLD_NS 115000000LL /* 115ms guarantees >=2x 50ms firmware scans */

typedef struct DM5DspMsg {
    int ch;
    uint32_t h0;
    uint32_t h1;
    uint32_t data[16];
} DM5DspMsg;

typedef struct DM5SrcInBuf {
    uint32_t ptr;
    uint32_t len;
    uint32_t flags;
    uint32_t ts_lo;
    uint32_t ts_hi;
    uint32_t extra;
    uint32_t frame_pos;
} DM5SrcInBuf;

typedef struct DM5SrcOutBuf {
    uint32_t ptr;
    uint32_t alloc;
} DM5SrcOutBuf;

typedef struct DM5PcmDmaSlot {
    int ch;
    uint32_t src;
    uint32_t dst;
    uint32_t len;
} DM5PcmDmaSlot;

typedef struct DM5MmioEvent {
    uint64_t seq;
    uint32_t pc;
    uint32_t addr;
    uint32_t val;
    uint8_t size;
    uint8_t is_write;
} DM5MmioEvent;

/* Board config: EMMA Mobile-1 D512 SoC is shared; these are the
 * board-level deltas. LS-100: entry +0xCC, 5x4 key matrix (rows
 * 86,108,109,85,111 x cols 7,3,2,8; REPORT-LS100-B), LCD 176x220
 * (pinned LS100-UI: LCDC timing struct at firmware 0x30099a7a has
 * H total/active 194/176, V total/active 238/220; IMC layer stride
 * 352 B = 176 RGB565 px, size reg 0x00dc00b0; panel interface
 * RGB666, UI layer RGB565). DM-5 stays 240x320.
 * dsp_desc_base: idsp driver channel descriptor array in firmware BSS
 * (3 channels, stride 0x68; +4 tx hdr ptr, +8 rx hdr ptr, +0x14 tx
 * data ptrs, +0x3c rx data ptrs). Firmware-version-specific:
 * DM-5 v1.51 = 0x31796ff0, LS-100 v1.40 = 0x3188b970 (literal at
 * 0x30167758, next to the 0xC002003C IPC literal at 0x3016775c;
 * channel init FUN_30167e9e, tx trigger FUN_301674d4). */
typedef struct OlympusBoard {
    const char *name;
    uint32_t entry_offset;
    int lcd_width, lcd_height;
    uint8_t key_rows[5];
    int key_nrows;
    uint8_t key_cols[4];
    int key_ncols;
    uint32_t dsp_desc_base;
    bool gio4_headphone; /* DM-5: GIO 4 = EAR jack (high=inserted);
                            LS-100: GIO 4 = HOLD (low=hold) */
} OlympusBoard;
static const OlympusBoard olympus_dm5_board = {
    "olympus-dm5", 0, DM5_LCD_WIDTH, DM5_LCD_HEIGHT,
    { 86, 108, 109, 85, 0 }, 4, { 7, 3, 2, 0 }, 3,
    0x31796ff0U, true,
};
static const OlympusBoard olympus_ls100_board = {
    "olympus-ls100", 0xCC, 176, 220,
    { 86, 108, 109, 85, 111 }, 5, { 7, 3, 2, 8 }, 4,
    0x3188b970U, false,
};

typedef struct DM5State {
    const OlympusBoard *board;
    ARMCPU *cpu;
    qemu_irq cpu_irq;
    qemu_irq cpu_fiq;

    /* Memory regions */
    MemoryRegion flash;
    MemoryRegion sdram;
    MemoryRegion sram;
    MemoryRegion ext80;

    MemoryRegion mmio_ab0_cs2;   /* 0x20000000 - 0x200FFFFF */
    MemoryRegion mmio_ab0_cfg;   /* 0x2FFF0000 - 0x2FFFFFFF */
    MemoryRegion mmio_hs;        /* 0x40000000 - 0x402FFFFF */
    MemoryRegion mmio_periph50;  /* 0x50000000 - 0x500FFFFF */
    MemoryRegion mmio_dsp;       /* 0x60000000 - 0x600FFFFF */
    MemoryRegion mmio_apb;       /* 0xC0000000 - 0xC01FFFFF */
    MemoryRegion mmio_usb;       /* 0xCC000000 - 0xCC0FFFFF */
    MemoryRegion mmio_memc;      /* 0x80000000 - 0x800FFFFF */

    /* Generic backing register stores for stateful readback */
    GHashTable *reg_store;

    /* AINT (0xC0020000, 96 IRQs: 3 x 32-bit words) */
    uint32_t aint_ien[3];
    uint32_t aint_raw[3];
    uint32_t aint_fiq_ien[3];

    /* Timers (TI0..3 at 0xC0000000, STI at 0xC0005000/E000) */
    QEMUTimer *tick_timer;
    int64_t tick_next_ns;
    uint32_t ti_ctrl[4];
    uint32_t ti_cmp[4];
    uint32_t ti_cnt[4];
    uint64_t tick_count;
    bool tick_enabled;

    /* Hot SMU registers cached to avoid GHashTable lookups on every WFI */
    uint32_t smu_0080;
    uint32_t smu_0220;
    uint32_t smu_0264;

    /* UART0 (0x50000000, 8250_em) */
    CharBackend uart0_chr;
    uint8_t uart0_rx[DM5_UART_RX_CAP];
    uint32_t uart0_rx_head;
    uint32_t uart0_rx_tail;
    uint32_t uart0_ier;
    uint32_t uart0_lcr;
    uint32_t uart0_mcr;
    uint32_t uart0_fcr;

    /* GIO (0xC0050000, 4 banks x 32 pins) + CHG (0xC0140000) + DM-5 Keypad/Switches/LEDs */
    uint32_t gio_dir[4];
    uint32_t gio_out[4];
    uint32_t gio_in[4];
    uint32_t gio_irq_en[4];
    uint32_t gio_irq_sts[4];
    uint32_t chg_pinsel[8];  /* 0xC0140200..0xC014021C (2 bits per GIO pin, 00=GPIO) */
    uint32_t chg_pull[16];   /* 0xC0140300..0xC014033C (4 bits per GIO pin, bit2=IE) */
    uint32_t key_mask;       /* logical DM-5 button bitmask */
    uint32_t boot_key_mask;  /* initial keys held from reset (-append bootkey=...) */
    uint32_t key_release_pending;
    int64_t key_down_ns[20];
    QEMUTimer *key_release_timer;
    bool hold_switch;
    bool headphone_inserted; /* DM-5 GIO 4, high = inserted */
    bool extmic_inserted;    /* DM-5 GIO 6, low = inserted */
    bool power_switch;
    bool usb_vbus;
    uint32_t led_state;      /* bit0=REC, bit1=PLAY, bit2=BACKLIGHT */
    uint32_t backlight_pwm;

    /* LCDC / Framebuffer (board geometry: DM-5 240x320, LS-100 176x220) */
    uint32_t lcd_fb_addr;
    uint32_t lcd_width;
    uint32_t lcd_height;
    uint32_t lcd_bpp;        /* 16 (RGB565) or 32 (XRGB8888) */
    uint32_t lcd_int_en;
    uint32_t lcd_int_sts;
    bool lcd_enabled;
    QEMUTimer *vsync_timer;
    int64_t vsync_next_ns;
    uint64_t vsync_count;

    /* Audio PCM0 (0x400D0000) + DMAC (0x40090000) ring buffer */
    uint8_t audio_ring[DM5_AUDIO_RING_SZ];
    uint32_t audio_wpos;
    uint32_t audio_rpos;
    uint32_t audio_count;
    uint32_t audio_sample_rate;
    uint32_t audio_channels;
    uint64_t audio_bytes_written;
    uint32_t dmac_src[30];
    uint32_t dmac_dst[30];
    uint32_t dmac_len[30];
    uint32_t dmac_mode[30];
    uint32_t dmac_int_sts[30];   /* per-channel status byte (0x10 = complete) */
    uint32_t dmac_int_en[30];
    uint32_t dmac_global_int;    /* 0x40098100 30-bit pending channel mask */
    QEMUTimer *pcm_tx_timer;
    QEMUTimer *pcm_rx_timer;
    int64_t pcm_tx_base_ns;
    int64_t pcm_tx_last_done_ns;
    uint64_t pcm_tx_frames;
    int64_t pcm_rx_base_ns;
    int64_t pcm_rx_last_done_ns;
    uint64_t pcm_rx_frames;
    DM5PcmDmaSlot pcm_tx_q[2];
    int pcm_tx_q_count;
    DM5PcmDmaSlot pcm_rx_q[2];
    int pcm_rx_q_count;

    /* SPXK701 DSP HLE (0x60000000 + IPC at 0xC002C030 / 0xC002003C / 0xC002005C) */
    uint32_t dsp_status;
    uint32_t dsp_cmd_count;
    uint32_t dsp_ipc_sts;
    int dsp_boot_remaining;
    bool dsp_rx_busy[3];
    DM5DspMsg dsp_msg_q[DM5_DSP_MSG_Q_CAP];
    int dsp_msg_q_head;
    int dsp_msg_q_tail;
    int dsp_msg_q_count;
    QEMUTimer *dsp_boot_timer;
    uint8_t *dsp_sram;

    /* SPXK701 OMX.NEC.EL.SRC (mod=3) & DVM (mod=6) Media Engine HLE */
    uint32_t src_in_sr;
    uint32_t src_out_sr;
    uint32_t src_in_ch;
    uint32_t src_out_ch;
    double src_phase;
    int16_t src_prev_l;
    int16_t src_prev_r;
    bool src_have_prev;
    DM5SrcInBuf src_in_q[DM5_SRC_BUF_Q_CAP];
    int src_in_head;
    int src_in_tail;
    int src_in_count;
    DM5SrcOutBuf src_out_q[DM5_SRC_BUF_Q_CAP];
    int src_out_head;
    int src_out_tail;
    int src_out_count;

    DM5SrcInBuf dvm_in_q[DM5_SRC_BUF_Q_CAP];
    int dvm_in_head;
    int dvm_in_tail;
    int dvm_in_count;
    DM5SrcOutBuf dvm_out_q[DM5_SRC_BUF_Q_CAP];
    int dvm_out_head;
    int dvm_out_tail;
    int dvm_out_count;

    /* EM1-D512 SDHI / eMMC controllers: ch0=0x50050000 (IRQ 5, microSD), ch1=0x50090000 (IRQ 29, eMMC) */
    BlockBackend *sd_blk;
    uint32_t sd_total_sectors;
    BlockBackend *emmc_blk;
    uint32_t emmc_total_sectors;
    uint8_t *fw_buf;
    size_t fw_size;
    struct {
        bool present;
        bool is_hc;
        bool app_cmd;
        uint16_t rca;
        uint16_t cmd;
        uint16_t arg0;
        uint16_t arg1;
        uint16_t stop;
        uint16_t seccnt;
        uint16_t rsp[8];
        uint16_t info1;
        uint16_t info2;
        uint16_t info1_mask;
        uint16_t info2_mask;
        uint16_t clk_ctrl;
        uint16_t blk_size;
        uint16_t option;
        uint16_t soft_rst;
        uint16_t ext_mode;
        /* Active data transfer state */
        bool xfer_active;
        bool xfer_is_write;
        uint8_t xfer_kind;       /* 0=block_io, 1=ext_csd, 2=bustest, 3=scr/ssr */
        uint32_t cur_lba;
        uint32_t blk_rem;
        uint32_t buf_pos;
        uint32_t buf_len;
        uint8_t blk_buf[512];
        uint8_t bustest_buf[64];
    } sdhi[2];

    /* EM1-D512 I2C0 (0x50040000, IRQ 33) & I2C1 (0x50030000, IRQ 39) */
    bool i2c_expect_addr[2];
    bool i2c_is_read[2];
    bool i2c_have_reg[2];
    uint8_t i2c_slave[2];
    uint8_t i2c_reg[2];
    uint16_t i2c_reg16[2];   /* ADAU1761 16-bit subaddress pointer */
    uint8_t i2c_sub_bytes[2]; /* subaddress bytes seen this write segment */
    uint8_t i2c_rx[2];
    uint32_t i2c_ctrl[2];
    GHashTable *i2c_regs; /* key=(ch<<24)|(slave<<16)|reg -> byte (reg 8 or 16 bit) */

    /* LS-100 Ricoh R2023 RTC (I2C1 slave 0x32): ticking BCD clock.
     * rtc_base_host = Unix time at rtc_base_virt_ns (virtual clock). */
    int64_t rtc_base_host;
    int64_t rtc_base_virt_ns;
    uint8_t rtc_regs[16]; /* non-time regs 7..15 (osc adj, alarms, ctrl) */
    uint8_t rtc_stage[7]; /* staged time registers (see dm5_r2023_write) */
    uint8_t rtc_stage_mask; /* bit per staged reg 0..6 */

    /* SPI0 (0xC0120000), SPI1 (0xC0130000), SPI2 (0x40130000) + virtual sbprc regs */
    uint32_t spi_tx[3];
    uint32_t spi_rx[3];
    GHashTable *spi_regs;

    /* EM1-D512 USB 2.0 UDC (0xCC010000, nbu2ss) + virtual CDC-ACM host (serial2) */
    CharBackend usb_chr;
    bool usb_chr_connected;
    QEMUTimer *udc_timer;
    uint32_t udc_ctrl;
    uint32_t udc_status;
    uint32_t udc_addr;
    uint32_t udc_int_sta;
    uint32_t udc_int_ena;
    uint32_t udc_setup0;
    uint32_t udc_setup1;
    uint32_t udc_ep0_ctrl;
    uint32_t udc_ep0_sta;
    uint32_t udc_ep0_iena;
    uint32_t udc_ep0_len;
    uint8_t  udc_ep0_tx[512];
    uint32_t udc_ep0_tx_len;
    uint8_t  udc_ep0_rx[512];
    uint32_t udc_ep0_rx_len;
    uint32_t udc_ep0_rx_pos;
    uint32_t udc_epn_ctrl[4];
    uint32_t udc_epn_sta[4];
    uint32_t udc_epn_iena[4];
    uint32_t udc_epn_mps[4];
    uint32_t udc_epn_len[4];
    uint8_t  udc_epn_tx[4][1024];
    uint32_t udc_epn_tx_len[4];
    uint8_t  udc_epn_rx[4][1024];
    uint32_t udc_epn_rx_len[4];
    uint32_t udc_epn_rx_pos[4];
    /* Host-to-device bulk ring fed by serial2 */
    uint8_t  udc_h2d_ring[4096];
    uint32_t udc_h2d_head;
    uint32_t udc_h2d_tail;
    /* Virtual CDC-ACM host state */
    bool     udc_vbus;
    bool     udc_dtr;
    bool     udc_dtr_dirty;
    bool     udc_configured;
    bool     udc_waiting_rsp;
    int      udc_host_state;
    uint16_t udc_desc_vid;
    uint16_t udc_desc_pid;
    uint16_t udc_cfg_total;
    uint8_t  udc_ep0_collect[512];
    uint32_t udc_ep0_collect_len;
    uint32_t udc_ep0_expect_len;
    uint32_t udc_enum_step_count;

    /* Boot options */
    uint32_t entry_pc;
    bool boot_sram;
    bool trace_mmio;
    bool trace_mmio_stderr;
    bool trace_bus; /* -append trace=bus: compact I2C/SPI transaction log */

    /* Bus-trace segment accumulation (per I2C channel) */
    bool bus_i2c_active[2];
    bool bus_i2c_read[2];
    uint8_t bus_i2c_slave[2];
    uint32_t bus_i2c_pc[2];
    uint8_t bus_i2c_data[2][24];
    int bus_i2c_len[2];   /* bytes stored in bus_i2c_data */
    int bus_i2c_total[2]; /* total bytes in segment */
    uint32_t bus_i2c_hash[2];

    /* MMIO Trace ring buffer + first-seen unique boot log */
    DM5MmioEvent mmio_log[DM5_MMIO_LOG_CAP];
    uint64_t mmio_seq;
    DM5MmioEvent mmio_first[512];
    uint32_t mmio_first_count;
    GHashTable *mmio_seen;

    /* dm5-ctl JSON-lines control backend */
    CharBackend ctl_chr;
    char ctl_line[4096];
    size_t ctl_line_len;
} DM5State;

static uint32_t dm5_get_pc(DM5State *s)
{
    if (!s->cpu) {
        return 0;
    }
    return s->cpu->env.regs[15];
}

static void dm5_log_mmio(DM5State *s, uint32_t addr, uint32_t val,
                         unsigned size, bool is_write)
{
    uint64_t idx = s->mmio_seq % DM5_MMIO_LOG_CAP;
    uint32_t pc = dm5_get_pc(s);
    s->mmio_log[idx].seq = s->mmio_seq++;
    s->mmio_log[idx].pc = pc;
    s->mmio_log[idx].addr = addr;
    s->mmio_log[idx].val = val;
    s->mmio_log[idx].size = (uint8_t)size;
    s->mmio_log[idx].is_write = is_write ? 1 : 0;

    if (s->mmio_first_count < 512 && s->mmio_seen) {
        uintptr_t key = ((uintptr_t)addr << 1) | (is_write ? 1U : 0U);
        if (!g_hash_table_contains(s->mmio_seen, (gpointer)key)) {
            g_hash_table_add(s->mmio_seen, (gpointer)key);
            s->mmio_first[s->mmio_first_count++] = s->mmio_log[idx];
        }
    }

    if (s->trace_mmio_stderr) {
        fprintf(stderr, "[DM5-MMIO] #%llu %s%u 0x%08x = 0x%08x (pc=0x%08x)\n",
                (unsigned long long)s->mmio_log[idx].seq,
                is_write ? "W" : "R", size * 8, addr, val, pc);
    }
}

/* -------------------- Bus transaction trace (-append trace=bus) --------------------
 * Logging only; no behavioural effect. One line per I2C segment (flushed at
 * STOP or repeated START) and per SPI TX word, to stderr:
 *   [BUS] I2C0 W slave=0x38 len=3 data=40 00 01 pc=0x30040xxx
 *   [BUS] I2C1 R slave=0x32 len=1 data=00 pc=0x3006xxxx
 *   [BUS] SPI0 tx=0x1234 reg=0x09 W data=0x34 rx=0x34 pc=0x30068xxx
 * Segments longer than 24 bytes print the first 24 plus total length and an
 * FNV-1a hash of the whole segment (SigmaDSP bulk loads). */

static void dm5_bus_i2c_flush(DM5State *s, int ch)
{
    if (!s->trace_bus || !s->bus_i2c_active[ch]) {
        return;
    }
    fprintf(stderr, "[BUS] I2C%d %c slave=0x%02x len=%d data=",
            ch, s->bus_i2c_read[ch] ? 'R' : 'W',
            s->bus_i2c_slave[ch], s->bus_i2c_total[ch]);
    for (int i = 0; i < s->bus_i2c_len[ch]; i++) {
        fprintf(stderr, "%s%02x", i ? " " : "", s->bus_i2c_data[ch][i]);
    }
    if (s->bus_i2c_total[ch] > s->bus_i2c_len[ch]) {
        fprintf(stderr, " ... hash=%08x", s->bus_i2c_hash[ch]);
    }
    fprintf(stderr, " pc=0x%08x\n", s->bus_i2c_pc[ch]);
    s->bus_i2c_active[ch] = false;
}

static void dm5_bus_i2c_byte(DM5State *s, int ch, uint8_t b)
{
    if (!s->trace_bus || !s->bus_i2c_active[ch]) {
        return;
    }
    if (s->bus_i2c_len[ch] < 24) {
        s->bus_i2c_data[ch][s->bus_i2c_len[ch]++] = b;
    }
    s->bus_i2c_total[ch]++;
    s->bus_i2c_hash[ch] = (s->bus_i2c_hash[ch] ^ b) * 16777619U;
}

static void dm5_bus_spi_log(DM5State *s, int ch, uint32_t tx, uint32_t rx)
{
    if (!s->trace_bus) {
        return;
    }
    fprintf(stderr, "[BUS] SPI%d tx=0x%04x reg=0x%02x %c data=0x%02x rx=0x%02x pc=0x%08x\n",
            ch, tx & 0xFFFFU, (tx >> 9) & 0x7FU,
            (tx & 0x100U) ? 'R' : 'W', tx & 0xFFU, rx & 0xFFU,
            dm5_get_pc(s));
}

/* -------------------- AINT (0xC0020000) -------------------- */

static void dm5_aint_update(DM5State *s)
{
    bool irq = false;
    bool fiq = false;
    for (int i = 0; i < 3; i++) {
        if (s->aint_raw[i] & s->aint_ien[i]) {
            irq = true;
        }
        if (s->aint_raw[i] & s->aint_fiq_ien[i]) {
            fiq = true;
        }
    }
    qemu_set_irq(s->cpu_irq, irq ? 1 : 0);
    qemu_set_irq(s->cpu_fiq, fiq ? 1 : 0);
}

static void dm5_aint_set_irq(DM5State *s, int irq, int level)
{
    if (irq < 0 || irq >= 96) {
        return;
    }
    int bank = irq / 32;
    uint32_t mask = 1U << (irq % 32);
    if (level) {
        s->aint_raw[bank] |= mask;
    } else {
        s->aint_raw[bank] &= ~mask;
    }
    dm5_aint_update(s);
}

static uint32_t dm5_aint_read(DM5State *s, uint32_t off)
{
    switch (off) {
    case 0x000: return s->aint_ien[0];
    case 0x004: return s->aint_ien[1];
    case 0x010: return s->aint_raw[0];
    case 0x014: return s->aint_raw[1];
    case 0x018: return s->aint_raw[0] & s->aint_ien[0]; /* IT0_MST0 */
    case 0x01C: return s->aint_raw[1] & s->aint_ien[1]; /* IT0_MST1 */
    case 0x100: return s->aint_ien[2];
    case 0x108: return s->aint_raw[2];
    case 0x10C: return s->aint_raw[2] & s->aint_ien[2]; /* IT0_MST2 */
    default:
        return GPOINTER_TO_UINT(g_hash_table_lookup(
            s->reg_store, GUINT_TO_POINTER(0xC0020000U + off)));
    }
}

static void dm5_dsp_enqueue_msg(DM5State *s, int ch, uint32_t h0, uint32_t h1,
                                const uint32_t *words)
{
    if (s->dsp_msg_q_count >= DM5_DSP_MSG_Q_CAP) {
        return;
    }
    DM5DspMsg *m = &s->dsp_msg_q[s->dsp_msg_q_tail];
    m->ch = ch;
    m->h0 = h0;
    m->h1 = h1;
    uint32_t nw = h1 & 0xFFFFU;
    if (nw > 16) {
        nw = 16;
    }
    memset(m->data, 0, sizeof(m->data));
    if (words && nw > 0) {
        memcpy(m->data, words, nw * sizeof(uint32_t));
    }
    s->dsp_msg_q_tail = (s->dsp_msg_q_tail + 1) % DM5_DSP_MSG_Q_CAP;
    s->dsp_msg_q_count++;
    timer_mod(s->dsp_boot_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 10000LL);
}

static uint32_t dm5_src_sr_from_code(uint16_t code)
{
    switch (code) {
    case 3:  return 48000;
    case 4:  return 44100;
    case 5:  return 32000;
    case 6:  return 24000;
    case 7:  return 22050;
    case 8:  return 16000;
    case 9:  return 12000;
    case 10: return 11025;
    case 11: return 8000;
    default: return 44100;
    }
}

static uint32_t dm5_src_ch_from_code(uint16_t code)
{
    if (code == 6) {
        return 1;
    }
    if (code == 7) {
        return 2;
    }
    return 2;
}

static void dm5_dsp_src_reset(DM5State *s)
{
    s->src_phase = 0.0;
    s->src_prev_l = 0;
    s->src_prev_r = 0;
    s->src_have_prev = false;
    s->src_in_head = s->src_in_tail = s->src_in_count = 0;
    s->src_out_head = s->src_out_tail = s->src_out_count = 0;
}

static void dm5_dsp_src_process(DM5State *s, int ch)
{
    uint32_t in_sr = s->src_in_sr ? s->src_in_sr : 16000U;
    uint32_t out_sr = s->src_out_sr ? s->src_out_sr : 44100U;
    uint32_t in_ch = s->src_in_ch ? s->src_in_ch : 1U;
    uint32_t out_ch = s->src_out_ch ? s->src_out_ch : 2U;
    uint32_t in_bpf = in_ch * 2U;
    uint32_t out_bpf = out_ch * 2U;
    double step = (double)in_sr / (double)out_sr;

    while (s->src_in_count > 0 && s->src_out_count > 0) {
        DM5SrcInBuf *ib = &s->src_in_q[s->src_in_head];
        DM5SrcOutBuf *ob = &s->src_out_q[s->src_out_head];
        bool is_eos = (ib->flags & 1U) != 0;
        uint32_t in_frames = ib->len / in_bpf;
        uint32_t max_out_frames = ob->alloc / out_bpf;
        if (max_out_frames > 16384U) {
            max_out_frames = 16384U;
        }

        if (in_frames == 0 || max_out_frames == 0) {
            uint32_t ev[8] = {
                0, 0, 0, 0, ib->flags, ib->ts_lo, ib->ts_hi, ib->extra
            };
            s->src_in_head = (s->src_in_head + 1) % DM5_SRC_BUF_Q_CAP;
            s->src_in_count--;
            s->src_out_head = (s->src_out_head + 1) % DM5_SRC_BUF_Q_CAP;
            s->src_out_count--;
            dm5_dsp_enqueue_msg(s, ch, (9U << 16) | 0x8000U | (3U << 8) | 0xFFU, 0, NULL);
            dm5_dsp_enqueue_msg(s, ch, (10U << 16) | 0x8000U | (3U << 8) | 0xFFU, 8, ev);
            continue;
        }

        uint32_t in_bytes = in_frames * in_bpf;
        g_autofree int16_t *in_pcm = g_malloc(in_bytes);
        if (ib->ptr >= DM5_SDRAM_BASE && ib->ptr + in_bytes <= DM5_SDRAM_BASE + DM5_SDRAM_SIZE) {
            address_space_read(&address_space_memory, ib->ptr,
                               MEMTXATTRS_UNSPECIFIED, in_pcm, in_bytes);
        } else {
            memset(in_pcm, 0, in_bytes);
        }

        g_autofree int16_t *out_pcm = g_malloc0(max_out_frames * out_bpf);
        double fpos = (ib->frame_pos == 0) ? s->src_phase : ((double)ib->frame_pos + s->src_phase);
        if (!s->src_have_prev && fpos < 0.0) {
            fpos = 0.0;
        }
        double limit = is_eos ? (double)in_frames : (double)(in_frames - 1U);
        if (limit < 0.0) {
            limit = 0.0;
        }

        uint32_t out_frames = 0;
        while (out_frames < max_out_frames && fpos < limit) {
            int idx = (int)floor(fpos);
            double frac = fpos - (double)idx;
            int16_t l0, r0, l1, r1;
            if (idx < 0) {
                l0 = s->src_prev_l;
                r0 = s->src_prev_r;
            } else {
                uint32_t u0 = (uint32_t)idx;
                if (u0 >= in_frames) u0 = in_frames - 1U;
                if (in_ch == 1U) {
                    l0 = r0 = (int16_t)le16_to_cpu((uint16_t)in_pcm[u0]);
                } else {
                    l0 = (int16_t)le16_to_cpu((uint16_t)in_pcm[u0 * 2U]);
                    r0 = (int16_t)le16_to_cpu((uint16_t)in_pcm[u0 * 2U + 1U]);
                }
            }
            int idx1 = idx + 1;
            if (idx1 < 0) {
                l1 = s->src_prev_l;
                r1 = s->src_prev_r;
            } else {
                uint32_t u1 = (uint32_t)idx1;
                if (u1 >= in_frames) u1 = in_frames - 1U;
                if (in_ch == 1U) {
                    l1 = r1 = (int16_t)le16_to_cpu((uint16_t)in_pcm[u1]);
                } else {
                    l1 = (int16_t)le16_to_cpu((uint16_t)in_pcm[u1 * 2U]);
                    r1 = (int16_t)le16_to_cpu((uint16_t)in_pcm[u1 * 2U + 1U]);
                }
            }
            int32_t lv = (int32_t)lrint((double)l0 * (1.0 - frac) + (double)l1 * frac);
            int32_t rv = (int32_t)lrint((double)r0 * (1.0 - frac) + (double)r1 * frac);
            if (lv > 32767) lv = 32767;
            if (lv < -32768) lv = -32768;
            if (rv > 32767) rv = 32767;
            if (rv < -32768) rv = -32768;

            if (out_ch == 1U) {
                int16_t mv = (int16_t)((lv + rv) / 2);
                out_pcm[out_frames] = (int16_t)cpu_to_le16((uint16_t)mv);
            } else {
                out_pcm[out_frames * 2U] = (int16_t)cpu_to_le16((uint16_t)(int16_t)lv);
                out_pcm[out_frames * 2U + 1U] = (int16_t)cpu_to_le16((uint16_t)(int16_t)rv);
            }
            out_frames++;
            fpos += step;
        }

        uint32_t out_bytes = out_frames * out_bpf;
        if (ob->ptr >= DM5_SDRAM_BASE && ob->ptr + out_bytes <= DM5_SDRAM_BASE + DM5_SDRAM_SIZE &&
            out_bytes > 0) {
            address_space_write(&address_space_memory, ob->ptr,
                                MEMTXATTRS_UNSPECIFIED, out_pcm, out_bytes);
        }

        bool in_done = (fpos >= limit);
        uint32_t out_flags = in_done ? ib->flags : (ib->flags & ~1U);
        uint32_t ts_lo = ib->ts_lo;
        uint32_t ts_hi = ib->ts_hi;
        uint32_t extra = ib->extra;

        if (in_done) {
            /* Save last input frame for smooth boundary interpolation into next buffer */
            uint32_t last = in_frames - 1U;
            if (in_ch == 1U) {
                s->src_prev_l = s->src_prev_r = (int16_t)le16_to_cpu((uint16_t)in_pcm[last]);
            } else {
                s->src_prev_l = (int16_t)le16_to_cpu((uint16_t)in_pcm[last * 2U]);
                s->src_prev_r = (int16_t)le16_to_cpu((uint16_t)in_pcm[last * 2U + 1U]);
            }
            s->src_have_prev = !is_eos;
            s->src_phase = is_eos ? 0.0 : (fpos - (double)in_frames);
            s->src_in_head = (s->src_in_head + 1) % DM5_SRC_BUF_Q_CAP;
            s->src_in_count--;
            dm5_dsp_enqueue_msg(s, ch, (9U << 16) | 0x8000U | (3U << 8) | 0xFFU, 0, NULL);
        } else {
            int base_f = (int)floor(fpos);
            if (base_f < 0) base_f = 0;
            ib->frame_pos = (uint32_t)base_f;
            s->src_phase = fpos - (double)base_f;
        }

        uint32_t ev[8] = {
            0, 0, 0, out_bytes, out_flags, ts_lo, ts_hi, extra
        };
        s->src_out_head = (s->src_out_head + 1) % DM5_SRC_BUF_Q_CAP;
        s->src_out_count--;
        dm5_dsp_enqueue_msg(s, ch, (10U << 16) | 0x8000U | (3U << 8) | 0xFFU, 8, ev);
    }
}

static void dm5_dsp_dvm_process(DM5State *s, int ch)
{
    while (s->dvm_in_count > 0 && s->dvm_out_count > 0) {
        DM5SrcInBuf *ib = &s->dvm_in_q[s->dvm_in_head];
        DM5SrcOutBuf *ob = &s->dvm_out_q[s->dvm_out_head];
        uint32_t rem = (ib->len > ib->frame_pos) ? (ib->len - ib->frame_pos) : 0;
        uint32_t chunk = (rem < ob->alloc) ? rem : ob->alloc;
        if (chunk > 0 &&
            ib->ptr + ib->frame_pos >= DM5_SDRAM_BASE &&
            ib->ptr + ib->frame_pos + chunk <= DM5_SDRAM_BASE + DM5_SDRAM_SIZE &&
            ob->ptr >= DM5_SDRAM_BASE &&
            ob->ptr + chunk <= DM5_SDRAM_BASE + DM5_SDRAM_SIZE) {
            g_autofree uint8_t *tmp = g_malloc(chunk);
            address_space_read(&address_space_memory, ib->ptr + ib->frame_pos,
                               MEMTXATTRS_UNSPECIFIED, tmp, chunk);
            address_space_write(&address_space_memory, ob->ptr,
                                MEMTXATTRS_UNSPECIFIED, tmp, chunk);
        }
        ib->frame_pos += chunk;
        bool in_done = (ib->frame_pos >= ib->len);
        uint32_t out_flags = in_done ? ib->flags : (ib->flags & ~1U);
        uint32_t ev[9] = {
            0, 0, 0, chunk, out_flags, ib->ts_lo, ib->ts_hi, ib->extra, 0
        };
        if (in_done) {
            s->dvm_in_head = (s->dvm_in_head + 1) % DM5_SRC_BUF_Q_CAP;
            s->dvm_in_count--;
            dm5_dsp_enqueue_msg(s, ch, (9U << 16) | 0x8000U | (6U << 8) | 0xFFU, 0, NULL);
        }
        s->dvm_out_head = (s->dvm_out_head + 1) % DM5_SRC_BUF_Q_CAP;
        s->dvm_out_count--;
        dm5_dsp_enqueue_msg(s, ch, (10U << 16) | 0x8000U | (6U << 8) | 0xFFU, 9, ev);
    }
}

static void dm5_dsp_handle_tx(DM5State *s, int ch)
{
    uint32_t desc_base = s->board->dsp_desc_base + (uint32_t)ch * 0x68U;
    uint32_t tx_hdr_ptr = 0;
    uint32_t tx_data_ptr = 0;
    address_space_read(&address_space_memory, desc_base + 4U,
                       MEMTXATTRS_UNSPECIFIED, &tx_hdr_ptr, 4);
    address_space_read(&address_space_memory, desc_base + 0x14U,
                       MEMTXATTRS_UNSPECIFIED, &tx_data_ptr, 4);
    tx_hdr_ptr = le32_to_cpu(tx_hdr_ptr);
    tx_data_ptr = le32_to_cpu(tx_data_ptr);

    if (tx_hdr_ptr < DM5_SDRAM_BASE || tx_hdr_ptr + 8 > DM5_SDRAM_BASE + DM5_SDRAM_SIZE) {
        return;
    }
    uint32_t hdr[2] = {0, 0};
    address_space_read(&address_space_memory, tx_hdr_ptr,
                       MEMTXATTRS_UNSPECIFIED, hdr, 8);
    uint32_t h0 = le32_to_cpu(hdr[0]);
    uint32_t h1 = le32_to_cpu(hdr[1]);
    uint32_t mod = (h0 >> 8) & 0xFU;
    uint32_t nw = h1 & 0xFFFFU;
    uint32_t w[16] = {0};
    if (nw > 0 && tx_data_ptr >= DM5_SDRAM_BASE &&
        tx_data_ptr + nw * 4U <= DM5_SDRAM_BASE + DM5_SDRAM_SIZE) {
        uint32_t to_read = nw > 16U ? 16U : nw;
        address_space_read(&address_space_memory, tx_data_ptr,
                           MEMTXATTRS_UNSPECIFIED, w, to_read * 4U);
        for (uint32_t i = 0; i < to_read; i++) {
            w[i] = le32_to_cpu(w[i]);
        }
    }

    uint32_t reply_h0 = h0 & 0x00003FFFU; /* status = 0 (OMF_OK), module|seq preserved */
    if (mod == 0) {
        dm5_dsp_enqueue_msg(s, ch, reply_h0, 0, NULL);
        return;
    }
    /* Media Engine command replies require bit 14 (0x4000) set (param_3 != 0 in FUN_300403b0) */
    reply_h0 |= 0x00004000U;

    uint16_t cmd = (uint16_t)(w[0] & 0xFFFFU);
    if (s->trace_mmio_stderr) {
        fprintf(stderr, "[DSP-TX] ch=%d h0=0x%08x h1=0x%08x mod=%u cmd=0x%04x w=[0x%x,0x%x,0x%x,0x%x,0x%x,0x%x,0x%x,0x%x]\n",
                ch, h0, h1, mod, cmd, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
    }
    if (mod == 3) {
        /* OMX.NEC.EL.SRC (Sample Rate Converter) */
        if (cmd == 0x000CU) {
            uint32_t rep[2] = { 0x0000000CU, 0x00053001U };
            dm5_dsp_enqueue_msg(s, ch, reply_h0, 2, rep);
        } else if (cmd == 0x0001U) {
            /* INIT/CONFIG: w[1]=(out_ch<<16)|out_sr, w[2]=(in_sr<<16)|bps, w[3]=in_ch */
            s->src_out_sr = dm5_src_sr_from_code((uint16_t)(w[1] & 0xFFFFU));
            s->src_out_ch = dm5_src_ch_from_code((uint16_t)((w[1] >> 16) & 0xFFFFU));
            s->src_in_sr  = dm5_src_sr_from_code((uint16_t)((w[2] >> 16) & 0xFFFFU));
            s->src_in_ch  = dm5_src_ch_from_code((uint16_t)(w[3] & 0xFFFFU));
            dm5_dsp_src_reset(s);
            uint32_t rep[1] = { 0x00000001U };
            dm5_dsp_enqueue_msg(s, ch, reply_h0, 1, rep);
        } else if (cmd == 0x0000U || cmd == 0x0002U) {
            dm5_dsp_src_reset(s);
            uint32_t rep[1] = { cmd };
            dm5_dsp_enqueue_msg(s, ch, reply_h0, 1, rep);
        } else if (cmd == 0x0007U) {
            /* EmptyThisBuffer */
            uint32_t rep[1] = { 0x00000007U };
            dm5_dsp_enqueue_msg(s, ch, reply_h0, 1, rep);
            if (s->src_in_count < DM5_SRC_BUF_Q_CAP) {
                DM5SrcInBuf *ib = &s->src_in_q[s->src_in_tail];
                ib->ptr = w[1];
                ib->len = w[3] & 0xFFFFU;
                ib->flags = w[4];
                ib->ts_lo = w[5];
                ib->ts_hi = w[6];
                ib->extra = w[7];
                ib->frame_pos = 0;
                s->src_in_tail = (s->src_in_tail + 1) % DM5_SRC_BUF_Q_CAP;
                s->src_in_count++;
            }
            dm5_dsp_src_process(s, ch);
        } else if (cmd == 0x000BU) {
            /* FillThisBuffer */
            uint32_t rep[1] = { 0x0000000BU };
            dm5_dsp_enqueue_msg(s, ch, reply_h0, 1, rep);
            if (s->src_out_count < DM5_SRC_BUF_Q_CAP) {
                DM5SrcOutBuf *ob = &s->src_out_q[s->src_out_tail];
                ob->ptr = w[1];
                ob->alloc = w[3] & 0xFFFFU;
                s->src_out_tail = (s->src_out_tail + 1) % DM5_SRC_BUF_Q_CAP;
                s->src_out_count++;
            }
            dm5_dsp_src_process(s, ch);
        } else {
            uint32_t rep[1] = { cmd };
            dm5_dsp_enqueue_msg(s, ch, reply_h0, 1, rep);
        }
        return;
    }

    if (mod == 6) {
        /* OMX.NEC.EL.DVM (Digital Voice / Speed Control pass-through HLE) */
        if (cmd == 0x000CU) {
            uint32_t rep[2] = { 0x0000000CU, 0x00053001U };
            dm5_dsp_enqueue_msg(s, ch, reply_h0, 2, rep);
        } else if (cmd == 0x0000U || cmd == 0x0001U || cmd == 0x0002U) {
            s->dvm_in_head = s->dvm_in_tail = s->dvm_in_count = 0;
            s->dvm_out_head = s->dvm_out_tail = s->dvm_out_count = 0;
            uint32_t rep[1] = { cmd };
            dm5_dsp_enqueue_msg(s, ch, reply_h0, 1, rep);
        } else if (cmd == 0x0007U) {
            uint32_t rep[1] = { 0x00000007U };
            dm5_dsp_enqueue_msg(s, ch, reply_h0, 1, rep);
            if (s->dvm_in_count < DM5_SRC_BUF_Q_CAP) {
                DM5SrcInBuf *ib = &s->dvm_in_q[s->dvm_in_tail];
                ib->ptr = w[1];
                ib->len = w[3];
                ib->flags = w[4];
                ib->ts_lo = w[5];
                ib->ts_hi = w[6];
                ib->extra = w[7];
                ib->frame_pos = 0;
                s->dvm_in_tail = (s->dvm_in_tail + 1) % DM5_SRC_BUF_Q_CAP;
                s->dvm_in_count++;
            }
            dm5_dsp_dvm_process(s, ch);
        } else if (cmd == 0x000BU) {
            uint32_t rep[1] = { 0x0000000BU };
            dm5_dsp_enqueue_msg(s, ch, reply_h0, 1, rep);
            if (s->dvm_out_count < DM5_SRC_BUF_Q_CAP) {
                DM5SrcOutBuf *ob = &s->dvm_out_q[s->dvm_out_tail];
                ob->ptr = w[1];
                ob->alloc = w[3];
                s->dvm_out_tail = (s->dvm_out_tail + 1) % DM5_SRC_BUF_Q_CAP;
                s->dvm_out_count++;
            }
            dm5_dsp_dvm_process(s, ch);
        } else {
            uint32_t rep[1] = { cmd };
            dm5_dsp_enqueue_msg(s, ch, reply_h0, 1, rep);
        }
        return;
    }

    /* Generic Media Engine fallback (EQ, NS, EUPHONY, REVERB, etc.) */
    if (cmd == 0x000CU) {
        uint32_t rep[2] = { 0x0000000CU, 0x00053001U };
        dm5_dsp_enqueue_msg(s, ch, reply_h0, 2, rep);
    } else {
        uint32_t rep[1] = { cmd };
        dm5_dsp_enqueue_msg(s, ch, reply_h0, 1, rep);
    }
}

static void dm5_aint_write(DM5State *s, uint32_t off, uint32_t val)
{
    switch (off) {
    case 0x000: s->aint_ien[0] |= val; dm5_aint_update(s); return;
    case 0x004: s->aint_ien[1] |= val; dm5_aint_update(s); return;
    case 0x008: s->aint_ien[0] &= ~val; dm5_aint_update(s); return;
    case 0x00C: s->aint_ien[1] &= ~val; dm5_aint_update(s); return;
    case 0x020: /* IT0_IIR0 clear bank 0 */
    case 0x310:
        s->aint_raw[0] &= ~val;
        dm5_aint_update(s);
        return;
    case 0x05C: /* DSP IPC interrupt clear (0xC002005C) */
        s->dsp_ipc_sts &= ~val;
        if (s->dsp_ipc_sts == 0) {
            s->aint_raw[0] &= ~(1U << 3);
        }
        dm5_aint_update(s);
        return;
    case 0x03C: /* ARM -> DSP IPC trigger & RX ACK (0xC002003C) */
        if (val & 0x38U) {
            /* Bits 3..5: ARM ACKed DSP->ARM RX on channels 0..2 */
            for (int ch = 0; ch < 3; ch++) {
                if (val & (1U << (ch + 3))) {
                    s->dsp_rx_busy[ch] = false;
                }
            }
            if ((val & 0x08U) && s->dsp_boot_remaining > 0) {
                timer_mod(s->dsp_boot_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 2000000LL);
            } else if (s->dsp_msg_q_count > 0) {
                timer_mod(s->dsp_boot_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 10000LL);
            }
        }
        if (val & 0x07U) {
            /* Acknowledge ARM->DSP send on channels 0..2 by setting bits 3..5 */
            s->dsp_cmd_count++;
            s->dsp_ipc_sts |= (val & 0x07U) << 3;
            dm5_aint_set_irq(s, 3, 1);
            for (int ch = 0; ch < 3; ch++) {
                if (val & (1U << ch)) {
                    dm5_dsp_handle_tx(s, ch);
                }
            }
        }
        return;
    case 0x024: /* IT0_IIR1 clear bank 1 */
    case 0x028:
    case 0x314:
        s->aint_raw[1] &= ~val;
        dm5_aint_update(s);
        return;
    case 0x100: s->aint_ien[2] |= val; dm5_aint_update(s); return;
    case 0x104: s->aint_ien[2] &= ~val; dm5_aint_update(s); return;
    case 0x110:
    case 0x318:
        s->aint_raw[2] &= ~val;
        dm5_aint_update(s);
        return;
    default:
        g_hash_table_insert(s->reg_store, GUINT_TO_POINTER(0xC0020000U + off),
                            GUINT_TO_POINTER(val));
        return;
    }
}

/* -------------------- UART0 (0x50000000, 8250_em) -------------------- */

static bool dm5_uart0_has_rx(DM5State *s)
{
    return s->uart0_rx_head != s->uart0_rx_tail;
}

static void dm5_uart0_update_irq(DM5State *s)
{
    /* EM1-D512 UART0 IRQ is typically AINT IRQ 8 (dintno 0x28) */
    bool rx_ready = dm5_uart0_has_rx(s) && (s->uart0_ier & 0x01);
    bool tx_empty = (s->uart0_ier & 0x02) != 0;
    dm5_aint_set_irq(s, 8, (rx_ready || tx_empty) ? 1 : 0);
}

static int dm5_uart0_can_receive(void *opaque)
{
    DM5State *s = opaque;
    uint32_t used = (s->uart0_rx_head - s->uart0_rx_tail) % DM5_UART_RX_CAP;
    return (int)(DM5_UART_RX_CAP - 1 - used);
}

static void dm5_uart0_receive(void *opaque, const uint8_t *buf, int size)
{
    DM5State *s = opaque;
    for (int i = 0; i < size; i++) {
        uint32_t next = (s->uart0_rx_head + 1) % DM5_UART_RX_CAP;
        if (next != s->uart0_rx_tail) {
            s->uart0_rx[s->uart0_rx_head] = buf[i];
            s->uart0_rx_head = next;
        }
    }
    dm5_uart0_update_irq(s);
}

static uint32_t dm5_uart0_read(DM5State *s, uint32_t off)
{
    switch (off) {
    case 0x00: /* RBR */
        if (dm5_uart0_has_rx(s)) {
            uint8_t c = s->uart0_rx[s->uart0_rx_tail];
            s->uart0_rx_tail = (s->uart0_rx_tail + 1) % DM5_UART_RX_CAP;
            dm5_uart0_update_irq(s);
            return c;
        }
        return 0;
    case 0x04: return s->uart0_ier;
    case 0x08: /* IIR */
        if (dm5_uart0_has_rx(s) && (s->uart0_ier & 0x01)) {
            return 0xC4; /* Received Data Available */
        }
        if (s->uart0_ier & 0x02) {
            return 0xC2; /* THRE */
        }
        return 0xC1; /* No interrupt pending */
    case 0x0C: return s->uart0_fcr;
    case 0x10: return s->uart0_lcr;
    case 0x14: return s->uart0_mcr;
    case 0x18: /* LSR (8250_em!) */
        return 0x60U | (dm5_uart0_has_rx(s) ? 0x01U : 0x00U);
    case 0x1C: return 0xB0; /* MSR: CTS|DSR|DCD */
    default: return 0;
    }
}

static void dm5_uart0_write(DM5State *s, uint32_t off, uint32_t val)
{
    switch (off) {
    case 0x00: { /* THR */
        if ((s->uart0_lcr & 0x80) == 0) {
            uint8_t ch = (uint8_t)(val & 0xFF);
            if (qemu_chr_fe_backend_connected(&s->uart0_chr)) {
                qemu_chr_fe_write_all(&s->uart0_chr, &ch, 1);
            }
        }
        break;
    }
    case 0x04: s->uart0_ier = val; dm5_uart0_update_irq(s); break;
    case 0x0C: s->uart0_fcr = val; break;
    case 0x10: s->uart0_lcr = val; break;
    case 0x14: s->uart0_mcr = val; break;
    default: break;
    }
}

/* -------------------- Audio PCM ring helper (always 4-byte frame aligned!) -------------------- */

static void dm5_audio_push(DM5State *s, const uint8_t *data, size_t len)
{
    uint32_t frame_align = (s->audio_channels ? s->audio_channels : 2U) * 2U;
    if (frame_align == 0) {
        frame_align = 4U;
    }
    len &= ~(size_t)(frame_align - 1U);
    if (len == 0) {
        return;
    }
    if (len >= DM5_AUDIO_RING_SZ) {
        data += len - DM5_AUDIO_RING_SZ;
        len = DM5_AUDIO_RING_SZ;
        s->audio_rpos = 0;
        s->audio_wpos = 0;
        s->audio_count = 0;
    } else if (s->audio_count + len > DM5_AUDIO_RING_SZ) {
        uint32_t overflow = (uint32_t)(s->audio_count + len - DM5_AUDIO_RING_SZ);
        overflow = (overflow + frame_align - 1U) & ~(frame_align - 1U);
        if (overflow > s->audio_count) {
            overflow = s->audio_count;
        }
        s->audio_rpos = (s->audio_rpos + overflow) % DM5_AUDIO_RING_SZ;
        s->audio_count -= overflow;
    }
    uint32_t first = DM5_AUDIO_RING_SZ - s->audio_wpos;
    if (first > len) {
        first = (uint32_t)len;
    }
    memcpy(s->audio_ring + s->audio_wpos, data, first);
    if (len > first) {
        memcpy(s->audio_ring, data + first, len - first);
    }
    s->audio_wpos = (s->audio_wpos + (uint32_t)len) % DM5_AUDIO_RING_SZ;
    s->audio_count += (uint32_t)len;
    s->audio_bytes_written += len;
}

/* -------------------- Timers (TI0-3 / STI / VSync) -------------------- */

static void dm5_tick_cb(void *opaque)
{
    DM5State *s = opaque;
    s->tick_count++;
    for (int i = 0; i < 4; i++) {
        s->ti_cnt[i] += 1000;
    }
    /* Deliver periodic timer IRQ on TI0 (AINT IRQ 54 = bank 1 bit 22) */
    if (s->tick_enabled) {
        if (s->aint_ien[1] & (1U << (54 - 32))) {
            dm5_aint_set_irq(s, 54, 1);
        }
    }
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->tick_next_ns += 1000000LL;
    if (s->tick_next_ns < now - 20000000LL) {
        s->tick_next_ns = now + 1000000LL;
    }
    timer_mod(s->tick_timer, s->tick_next_ns);
}

static void dm5_dsp_boot_cb(void *opaque)
{
    DM5State *s = opaque;
    if (s->dsp_boot_remaining > 0) {
        if (s->dsp_rx_busy[0]) {
            return;
        }
        /*
         * Read ch0 DSP->ARM shared header pointer from
         * *(uint32_t *)(dsp_desc_base + 8) (initialized by the idsp
         * driver channel init) and deliver boot-ready message
         * 0x00FF4000 (len=0) expected 3x by FUN_301d2374 (states 0x3e5..0x3e7).
         */
        uint32_t hdr_addr = 0;
        address_space_read(&address_space_memory, s->board->dsp_desc_base + 8U,
                           MEMTXATTRS_UNSPECIFIED, &hdr_addr, 4);
        hdr_addr = le32_to_cpu(hdr_addr);
        if (hdr_addr >= DM5_SDRAM_BASE && hdr_addr + 8 <= DM5_SDRAM_BASE + DM5_SDRAM_SIZE) {
            uint32_t msg[2] = { cpu_to_le32(0x00FF4000U), cpu_to_le32(0x00000000U) };
            address_space_write(&address_space_memory, hdr_addr,
                                MEMTXATTRS_UNSPECIFIED, msg, sizeof(msg));
            s->dsp_boot_remaining--;
            s->dsp_rx_busy[0] = true;
            s->dsp_ipc_sts |= 0x01U; /* ch0 DSP->ARM message pending */
            dm5_aint_set_irq(s, 3, 1);
        }
        return;
    }

    /* Pump queued DSP->ARM messages for any non-busy channel */
    while (s->dsp_msg_q_count > 0) {
        DM5DspMsg *m = &s->dsp_msg_q[s->dsp_msg_q_head];
        int ch = m->ch;
        if (ch < 0 || ch >= 3) {
            s->dsp_msg_q_head = (s->dsp_msg_q_head + 1) % DM5_DSP_MSG_Q_CAP;
            s->dsp_msg_q_count--;
            continue;
        }
        if (s->dsp_rx_busy[ch]) {
            break;
        }
        uint32_t desc_base = s->board->dsp_desc_base + (uint32_t)ch * 0x68U;
        uint32_t rx_hdr_ptr = 0;
        uint32_t rx_data_ptr = 0;
        address_space_read(&address_space_memory, desc_base + 8U,
                           MEMTXATTRS_UNSPECIFIED, &rx_hdr_ptr, 4);
        address_space_read(&address_space_memory, desc_base + 0x3CU,
                           MEMTXATTRS_UNSPECIFIED, &rx_data_ptr, 4);
        rx_hdr_ptr = le32_to_cpu(rx_hdr_ptr);
        rx_data_ptr = le32_to_cpu(rx_data_ptr);

        uint32_t nw = m->h1 & 0xFFFFU;
        if (nw > 16U) {
            nw = 16U;
        }
        if (nw > 0 && rx_data_ptr >= DM5_SDRAM_BASE &&
            rx_data_ptr + nw * 4U <= DM5_SDRAM_BASE + DM5_SDRAM_SIZE) {
            uint32_t le_words[16];
            for (uint32_t i = 0; i < nw; i++) {
                le_words[i] = cpu_to_le32(m->data[i]);
            }
            address_space_write(&address_space_memory, rx_data_ptr,
                                MEMTXATTRS_UNSPECIFIED, le_words, nw * 4U);
        }
        if (rx_hdr_ptr >= DM5_SDRAM_BASE && rx_hdr_ptr + 8 <= DM5_SDRAM_BASE + DM5_SDRAM_SIZE) {
            uint32_t hdr[2] = { cpu_to_le32(m->h0), cpu_to_le32(m->h1) };
            address_space_write(&address_space_memory, rx_hdr_ptr,
                                MEMTXATTRS_UNSPECIFIED, hdr, sizeof(hdr));
            s->dsp_rx_busy[ch] = true;
            s->dsp_ipc_sts |= (1U << ch);
            dm5_aint_set_irq(s, 3, 1);
        }
        s->dsp_msg_q_head = (s->dsp_msg_q_head + 1) % DM5_DSP_MSG_Q_CAP;
        s->dsp_msg_q_count--;
    }
}

static void dm5_vsync_cb(void *opaque)
{
    DM5State *s = opaque;
    s->vsync_count++;
    if ((s->lcd_int_en & 0x1FU) && (s->aint_ien[0] & (1U << 20))) {
        s->lcd_int_sts |= (s->lcd_int_en & 0x01U) ? 0x01U : (s->lcd_int_en & 0x1FU);
        dm5_aint_set_irq(s, 20, 1); /* LCDC dintno 0x34 -> IRQ 20 */
    }
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->vsync_next_ns += 16666667LL;
    if (s->vsync_next_ns < now - 50000000LL) {
        s->vsync_next_ns = now + 16666667LL;
    }
    timer_mod(s->vsync_timer, s->vsync_next_ns);
}

static void dm5_key_schedule_release(DM5State *s)
{
    int64_t earliest = INT64_MAX;
    for (int b = 0; b < 20; b++) {
        if (s->key_release_pending & (1U << b)) {
            int64_t target = s->key_down_ns[b] + DM5_KEY_MIN_HOLD_NS;
            if (target < earliest) {
                earliest = target;
            }
        }
    }
    if (earliest != INT64_MAX) {
        timer_mod(s->key_release_timer, earliest);
    } else {
        timer_del(s->key_release_timer);
    }
}

static void dm5_key_release_cb(void *opaque)
{
    DM5State *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    for (int b = 0; b < 20; b++) {
        uint32_t bit = 1U << b;
        if ((s->key_release_pending & bit) && (now - s->key_down_ns[b] >= DM5_KEY_MIN_HOLD_NS)) {
            s->key_mask &= ~bit;
            s->key_release_pending &= ~bit;
        }
    }
    dm5_key_schedule_release(s);
}

/* -------------------- APB MMIO (0xC0000000 - 0xC01FFFFF) -------------------- */

static uint64_t dm5_apb_read(void *opaque, hwaddr offset, unsigned size)
{
    DM5State *s = opaque;
    uint32_t addr = 0xC0000000U + (uint32_t)offset;
    uint32_t val = 0;

    if (addr >= 0xC0020000U && addr < 0xC0021000U) {
        val = dm5_aint_read(s, addr - 0xC0020000U);
    } else if (addr == 0xC002C030U) {
        val = s->dsp_ipc_sts;
    } else if (addr >= 0xC0000000U && addr < 0xC0000400U) {
        int ch = (addr - 0xC0000000U) / 0x100;
        uint32_t roff = addr & 0xFF;
        if (roff == 0x0C) {
            uint32_t mod = s->ti_cmp[ch] ? (s->ti_cmp[ch] + 1U) : 1000U;
            val = (uint32_t)((qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 1000ULL) % mod);
        } else if (roff == 0x00) {
            val = s->ti_ctrl[ch];
        } else if (roff == 0x08) {
            val = s->ti_cmp[ch];
        } else {
            val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr)));
        }
    } else if (addr >= 0xC0050000U && addr < 0xC0051000U) {
        /* EM1-D512 GIO: banks 0..2 at +0x00/+0x40/+0x80, bank 3 at +0x200
         * +0x00 GIO_E1, +0x04 GIO_E0, +0x08 GIO_OL, +0x0C GIO_OH, +0x10 GIO_I */
        int bank = (addr >= 0xC0050200U) ? 3 : ((addr - 0xC0050000U) / 0x40);
        uint32_t roff = (addr >= 0xC0050200U) ? (addr - 0xC0050200U) : ((addr - 0xC0050000U) & 0x3F);
        if (bank >= 0 && bank < 4) {
            if (roff == 0x00) {
                val = s->gio_dir[bank];
            } else if (roff == 0x04) {
                val = ~s->gio_dir[bank];
            } else if (roff == 0x08) {
                val = s->gio_out[bank] & 0xFFFFU;
            } else if (roff == 0x0C) {
                val = (s->gio_out[bank] >> 16) & 0xFFFFU;
            } else if (roff == 0x10) {
                /* Compute live GIO_I including 4x3 keypad matrix (rows 86,108,109,85 -> cols 7,3,2)
                 * Enforces EM1-D512 CHG_PINSEL (0xC0140200..21C == 00) and CHG_PULL input-enable
                 * (0xC0140300 nibble bit 2) so Stage-1 and OS code must configure pinmux accurately. */
                val = s->gio_in[bank];
                if (bank == 0) {
                    const OlympusBoard *bd = s->board;
                    uint32_t col_active_mask = 0;
                    for (int c = 0; c < bd->key_ncols; c++) {
                        uint8_t cp = bd->key_cols[c];
                        bool col_gpio = (((s->chg_pinsel[cp / 16] >> ((cp % 16) * 2)) & 3U) == 0U);
                        bool col_pull_ie = (((s->chg_pull[cp / 8] >> ((cp % 8) * 4)) & 0x4U) != 0U);
                        if (col_gpio && col_pull_ie) {
                            col_active_mask |= (1U << cp);
                            val |= (1U << cp);
                        } else {
                            val &= ~(1U << cp);
                        }
                    }
                    for (int r = 0; r < bd->key_nrows; r++) {
                        uint8_t rp = bd->key_rows[r];
                        bool row_gpio = (((s->chg_pinsel[rp / 16] >> ((rp % 16) * 2)) & 3U) == 0U);
                        bool row_out_en = ((s->gio_dir[rp / 32] & (1U << (rp % 32))) != 0U);
                        bool row_low = row_gpio && row_out_en &&
                                       ((s->gio_out[rp / 32] & (1U << (rp % 32))) == 0U);
                        if (row_low) {
                            for (int c = 0; c < bd->key_ncols; c++) {
                                if ((col_active_mask & (1U << bd->key_cols[c])) &&
                                    (s->key_mask & (1U << (r * bd->key_ncols + c)))) {
                                    val &= ~(1U << bd->key_cols[c]);
                                }
                            }
                        }
                    }
                    if (bd->gio4_headphone) {
                        /* DM-5: GIO 4 is the EAR jack switch, polled by
                         * FUN_3002ee9c (v1.51); high = headphones in,
                         * which routes codec output away from speaker.
                         * GIO 6 is the external-mic jack, low = in. */
                        if (s->headphone_inserted) {
                            val |= (1U << 4);
                        } else {
                            val &= ~(1U << 4);
                        }
                        if (s->extmic_inserted) {
                            val &= ~(1U << 6);
                        } else {
                            val |= (1U << 6);
                        }
                    } else {
                        /* LS-100: direct HOLD switch on GIO 4
                         * (1=normal, 0=HOLD) */
                        if (s->hold_switch) {
                            val &= ~(1U << 4);
                        } else {
                            val |= (1U << 4);
                        }
                    }
                }
            } else if (roff == 0x24) {
                val = s->gio_irq_sts[bank];
            } else {
                val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr)));
            }
        }
    } else if ((addr >= 0xC0120000U && addr < 0xC0121000U) ||
               (addr >= 0xC0130000U && addr < 0xC0131000U)) {
        int ch = (addr >= 0xC0130000U) ? 1 : 0;
        uint32_t roff = addr & 0xFFFU;
        if (roff == 0x08) {
            val = 0x8040U; /* TX_READY | RX_READY, BUSY=0 */
        } else if (roff == 0x14) {
            val = s->spi_rx[ch];
        } else {
            val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr)));
        }
    } else if (addr == 0xC0110080U) {
        /* SMU power mode/status: reflect requested mode (bits 3:0) in bits 11:8 */
        uint32_t mode = s->smu_0080 & 0xFU;
        val = (s->smu_0080 & ~0xF00U) | (mode << 8);
    } else if (addr == 0xC0110220U) {
        val = s->smu_0220;
    } else if (addr == 0xC0110098U) {
        /* SMU PLL2 status: low nibble == 0 means locked */
        val = 0;
    } else if (addr == 0xC011023CU) {
        /* SMU DSP power domain status: bit 1 mirrors bit 0 of 0xC0110264 */
        val = (s->smu_0264 & 1U) ? 0x2U : 0x0U;
    } else if (addr == 0xC00A2020U) {
        /* Boot MEMC/storage controller ready bit 1 */
        val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr))) | 0x2U;
    } else if (addr == 0xC00A2010U || addr == 0xC00A1010U) {
        /* Boot MEMC/storage controller ready bits 0x300 (polled at 0xA0000B50) */
        val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr))) | 0x300U;
    } else if (addr >= 0xC0140200U && addr < 0xC0140220U) {
        val = s->chg_pinsel[(addr - 0xC0140200U) >> 2];
    } else if (addr >= 0xC0140300U && addr < 0xC0140340U) {
        val = s->chg_pull[(addr - 0xC0140300U) >> 2];
    } else {
        val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr)));
    }

    if (s->trace_mmio) {
        dm5_log_mmio(s, addr, val, size, false);
    }
    return val;
}

static void dm5_apb_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    DM5State *s = opaque;
    uint32_t addr = 0xC0000000U + (uint32_t)offset;
    uint32_t val = (uint32_t)value;

    if (s->trace_mmio) {
        dm5_log_mmio(s, addr, val, size, true);
    }

    if (addr >= 0xC0020000U && addr < 0xC0021000U) {
        dm5_aint_write(s, addr - 0xC0020000U, val);
        return;
    }
    if (addr == 0xC0110080U) {
        s->smu_0080 = val;
        return;
    }
    if (addr == 0xC0110220U) {
        s->smu_0220 = val;
        return;
    }
    if (addr == 0xC0110264U) {
        s->smu_0264 = val;
        return;
    }
    if (addr >= 0xC0000000U && addr < 0xC0000400U) {
        int ch = (addr - 0xC0000000U) / 0x100;
        uint32_t roff = addr & 0xFF;
        if (roff == 0x00) {
            s->ti_ctrl[ch] = val;
            if (val & 1) {
                s->tick_enabled = true;
            }
        } else if (roff == 0x08) {
            s->ti_cmp[ch] = val;
        }
    } else if (addr >= 0xC0050000U && addr < 0xC0051000U) {
        int bank = (addr >= 0xC0050200U) ? 3 : ((addr - 0xC0050000U) / 0x40);
        uint32_t roff = (addr >= 0xC0050200U) ? (addr - 0xC0050200U) : ((addr - 0xC0050000U) & 0x3F);
        if (bank >= 0 && bank < 4) {
            if (roff == 0x00) {
                /* GIO_E1: set output enable bits */
                s->gio_dir[bank] |= val;
            } else if (roff == 0x04) {
                /* GIO_E0: clear output enable bits (set input) */
                s->gio_dir[bank] &= ~val;
            } else if (roff == 0x08) {
                /* GIO_OL: masked write to pins 0..15 (mask=bits 31:16, data=bits 15:0) */
                uint32_t mask = (val >> 16) & 0xFFFFU;
                uint32_t data = val & 0xFFFFU;
                s->gio_out[bank] = (s->gio_out[bank] & ~mask) | (data & mask);
            } else if (roff == 0x0C) {
                /* GIO_OH: masked write to pins 16..31 (mask=bits 31:16, data=bits 15:0) */
                uint32_t mask = ((val >> 16) & 0xFFFFU) << 16;
                uint32_t data = (val & 0xFFFFU) << 16;
                s->gio_out[bank] = (s->gio_out[bank] & ~mask) | (data & mask);
            } else if (roff == 0x28) {
                /* GIO_IIR: clear GPIO interrupt status */
                s->gio_irq_sts[bank] &= ~val;
                if (s->gio_irq_sts[0] == 0 && s->gio_irq_sts[1] == 0 &&
                    s->gio_irq_sts[2] == 0 && s->gio_irq_sts[3] == 0) {
                    dm5_aint_set_irq(s, 50, 0);
                }
            }
            /* Track REC / PLAY LEDs on GIO 14 (0x0E) / GIO 15 (0x0F) */
            if (bank == 0) {
                uint32_t leds = (s->led_state & ~0x3U);
                if (s->gio_out[0] & (1U << 14)) leds |= 0x1U;
                if (s->gio_out[0] & (1U << 15)) leds |= 0x2U;
                s->led_state = leds;
            }
        }
    } else if ((addr >= 0xC0120000U && addr < 0xC0121000U) ||
               (addr >= 0xC0130000U && addr < 0xC0131000U)) {
        int ch = (addr >= 0xC0130000U) ? 1 : 0;
        uint32_t roff = addr & 0xFFFU;
        if (roff == 0x10) {
            s->spi_tx[ch] = val;
            uint32_t reg_addr = (val >> 9) & 0x7FU;
            bool is_read = (val & 0x100U) != 0;
            uint32_t key = ((uint32_t)ch << 8) | reg_addr;
            if (is_read) {
                uint32_t rv = GPOINTER_TO_UINT(g_hash_table_lookup(s->spi_regs, GUINT_TO_POINTER(key)));
                if (ch == 0 && reg_addr == 4U) {
                    /* sbprc reg 4 bit 0 is live active-low microSD Card
                     * Detect (0=inserted, 1=absent). Traced on LS-100
                     * too: reg 3/4 read pairs at boot, reg4=1 with no
                     * SD drive and UART "CARD OUT". (DM-5 sbprc is on
                     * SPI1, so this ch0 path is LS-100-only in practice.) */
                    rv = (rv & ~1U) | (s->sdhi[0].present ? 0U : 1U);
                }
                if (ch == 0 && s->board == &olympus_ls100_board) {
                    /* LS-100 SBPRC status/ADC defaults:
                     *  reg 0x01 bit0: firmware only ever waits for this
                     *    bit to become 1 (power-off/suspend poll loops
                     *    FUN_30068e9c/FUN_30069276) and never writes
                     *    reg 1; returning 0 hangs power-off forever.
                     *    Other bits (VBUS/DCIN/card/hold inputs, exact
                     *    mapping unknown) read 0 = not asserted.
                     *  reg 0x62: second ADC channel, 5-sample averaged
                     *    in FUN_30073746; <0x5e critical, >=0x76 full.
                     *    0x70 = healthy charge (inference). Not read at
                     *    boot (bus-traced).
                     *  reg 0x55: main battery ADC, 5-sample averaged in
                     *    FUN_3002fa02 (ADC ctrl reg 0x52 |= 1 first);
                     *    average <0x5a runs the power-off sequence
                     *    FUN_3002f8f0, <0x86 enters the "Battery low"
                     *    state (ClrActiveLCD, display sleep, keys
                     *    ignored). 0xA0 = healthy charge (inference;
                     *    0x80 was measured to trigger Battery low,
                     *    0x90/0xFF rest at the Time & Date wizard). */
                    if (reg_addr == 0x01U) {
                        rv |= 0x01U;
                    } else if (reg_addr == 0x62U) {
                        rv = 0x70U;
                    } else if (reg_addr == 0x55U) {
                        /* Firmware writes 0xFF here before reading
                         * (traced); that is a convert/start strobe, not
                         * data, so reads return the ADC value, not the
                         * stored write. */
                        rv = 0xA0U;
                    }
                }
                s->spi_rx[ch] = rv;
            } else {
                g_hash_table_insert(s->spi_regs, GUINT_TO_POINTER(key), GUINT_TO_POINTER(val & 0xFFU));
                s->spi_rx[ch] = val & 0xFFU;
            }
            if (ch == 0 && !is_read && reg_addr == 0x49U &&
                s->board == &olympus_ls100_board) {
                /* SBPRC backlight PWM duty (traced fade-in ramp
                 * 0x00 -> 0xAC in +8 steps with regs 0x46=3, 0x47=1,
                 * 0x4C=0x5F; inference). Expose to the UI LED state. */
                s->backlight_pwm = val & 0xFFU;
                if (s->backlight_pwm > 0) {
                    s->led_state |= 0x4;
                } else {
                    s->led_state &= ~0x4U;
                }
            }
            dm5_bus_spi_log(s, ch, val, s->spi_rx[ch]);
        }
    } else if (addr == 0xC0110000U && val == 0U) {
        /* SMU DSP reset deasserted (FUN_301c5ab6(0)): deliver 3 boot-ready IPC phases */
        s->dsp_boot_remaining = 3;
        timer_mod(s->dsp_boot_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 5000000LL);
    } else if (addr >= 0xC0140200U && addr < 0xC0140220U) {
        s->chg_pinsel[(addr - 0xC0140200U) >> 2] = val;
    } else if (addr >= 0xC0140300U && addr < 0xC0140340U) {
        s->chg_pull[(addr - 0xC0140300U) >> 2] = val;
    } else if (addr >= 0xC0101000U && addr < 0xC0102000U) {
        /* Backlight / PWM / LEDC */
        s->backlight_pwm = val & 0xFF;
        if (s->backlight_pwm > 0) {
            s->led_state |= 0x4;
        } else {
            s->led_state &= ~0x4U;
        }
    }

    g_hash_table_insert(s->reg_store, GUINT_TO_POINTER(addr), GUINT_TO_POINTER(val));
}

/* -------------------- EM1-D512 SDHI / eMMC (0x50050000 IRQ 5, 0x50090000 IRQ 29) -------------------- */

static void dm5_sdhi_update_irq(DM5State *s, int ch)
{
    int irq = (ch == 0) ? 5 : 29;
    uint16_t p1 = s->sdhi[ch].info1 & (uint16_t)(~s->sdhi[ch].info1_mask) & 0x001DU;
    uint16_t p2 = s->sdhi[ch].info2 & (uint16_t)(~s->sdhi[ch].info2_mask) & 0x83FFU;
    dm5_aint_set_irq(s, irq, (p1 || p2) ? 1 : 0);
}

static void dm5_sdhi_set_resp32(DM5State *s, int ch, uint32_t r)
{
    s->sdhi[ch].rsp[0] = (uint16_t)(r & 0xFFFFU);
    s->sdhi[ch].rsp[1] = (uint16_t)((r >> 16) & 0xFFFFU);
}

static void dm5_sdhi_set_resp128(DM5State *s, int ch, const uint8_t b[16])
{
    s->sdhi[ch].rsp[7] = (uint16_t)b[0];
    s->sdhi[ch].rsp[6] = ((uint16_t)b[1] << 8) | b[2];
    s->sdhi[ch].rsp[5] = ((uint16_t)b[3] << 8) | b[4];
    s->sdhi[ch].rsp[4] = ((uint16_t)b[5] << 8) | b[6];
    s->sdhi[ch].rsp[3] = ((uint16_t)b[7] << 8) | b[8];
    s->sdhi[ch].rsp[2] = ((uint16_t)b[9] << 8) | b[10];
    s->sdhi[ch].rsp[1] = ((uint16_t)b[11] << 8) | b[12];
    s->sdhi[ch].rsp[0] = ((uint16_t)b[13] << 8) | b[14];
}

static void dm5_sdhi_load_block(DM5State *s, int ch)
{
    BlockBackend *blk = (ch == 1) ? s->emmc_blk : s->sd_blk;
    memset(s->sdhi[ch].blk_buf, 0, sizeof(s->sdhi[ch].blk_buf));
    if (s->sdhi[ch].xfer_kind == 0 && blk) {
        if (blk_pread(blk, (int64_t)s->sdhi[ch].cur_lba * 512, 512,
                      s->sdhi[ch].blk_buf, 0) < 0) {
            memset(s->sdhi[ch].blk_buf, 0, 512);
        }
    } else if (s->sdhi[ch].xfer_kind == 1) {
        /* MMC 4.3 EXT_CSD (512 bytes) */
        uint32_t nsec = s->emmc_total_sectors ? s->emmc_total_sectors : (192U * 2048U);
        s->sdhi[ch].blk_buf[185] = 0x00; /* HS_TIMING */
        s->sdhi[ch].blk_buf[192] = 0x03; /* EXT_CSD_REV = 1.3 (MMC 4.3) */
        s->sdhi[ch].blk_buf[194] = 0x02; /* CSD_STRUCTURE = 1.2 */
        s->sdhi[ch].blk_buf[196] = 0x03; /* CARD_TYPE = 26MHz + 52MHz */
        s->sdhi[ch].blk_buf[200] = 0x11;
        s->sdhi[ch].blk_buf[201] = 0x11;
        s->sdhi[ch].blk_buf[202] = 0x11;
        s->sdhi[ch].blk_buf[203] = 0x11;
        s->sdhi[ch].blk_buf[212] = (uint8_t)(nsec & 0xFFU);
        s->sdhi[ch].blk_buf[213] = (uint8_t)((nsec >> 8) & 0xFFU);
        s->sdhi[ch].blk_buf[214] = (uint8_t)((nsec >> 16) & 0xFFU);
        s->sdhi[ch].blk_buf[215] = (uint8_t)((nsec >> 24) & 0xFFU);
        s->sdhi[ch].blk_buf[221] = 0x01; /* HC_WP_GRP_SIZE */
        s->sdhi[ch].blk_buf[224] = 0x01; /* HC_ERASE_GRP_SIZE */
        s->sdhi[ch].blk_buf[226] = 0x08; /* BOOT_SIZE_MULT */
        s->sdhi[ch].blk_buf[228] = 0x01; /* BOOT_INFO */
        s->sdhi[ch].blk_buf[231] = 0x01; /* SEC_FEATURE_SUPPORT */
    } else if (s->sdhi[ch].xfer_kind == 2) {
        /* MMC CMD14 BUSTEST_R returns bitwise inverse of CMD19 pattern */
        for (size_t i = 0; i < 64; i++) {
            s->sdhi[ch].blk_buf[i] = (uint8_t)(~s->sdhi[ch].bustest_buf[i]);
        }
    } else if (s->sdhi[ch].xfer_kind == 4) {
        /* SD ACMD51 SCR (8 bytes): SD Spec v2.0, 1-bit & 4-bit bus widths */
        s->sdhi[ch].blk_buf[0] = 0x02;
        s->sdhi[ch].blk_buf[1] = 0x35;
    } else if (s->sdhi[ch].xfer_kind == 5) {
        /* SD CMD6 SWITCH_FUNC status (64 bytes): group 1 default/high-speed supported */
        s->sdhi[ch].blk_buf[1] = 0x64;
        s->sdhi[ch].blk_buf[13] = 0x03;
    }
    s->sdhi[ch].buf_pos = 0;
    s->sdhi[ch].buf_len = s->sdhi[ch].blk_size ? s->sdhi[ch].blk_size : 512;
    if (s->sdhi[ch].buf_len > 512) {
        s->sdhi[ch].buf_len = 512;
    }
}

static void dm5_sdhi_commit_block(DM5State *s, int ch)
{
    BlockBackend *blk = (ch == 1) ? s->emmc_blk : s->sd_blk;
    if (s->sdhi[ch].xfer_kind == 0 && blk) {
        blk_pwrite(blk, (int64_t)s->sdhi[ch].cur_lba * 512, 512,
                   s->sdhi[ch].blk_buf, 0);
    } else if (s->sdhi[ch].xfer_kind == 2) {
        memcpy(s->sdhi[ch].bustest_buf, s->sdhi[ch].blk_buf, 64);
    }
}

static void dm5_sdhi_exec_cmd(DM5State *s, int ch, uint16_t cmd_reg)
{
    uint32_t cmd = cmd_reg & 0x3FU;
    uint32_t arg = ((uint32_t)s->sdhi[ch].arg1 << 16) | s->sdhi[ch].arg0;
    bool has_data = (cmd_reg & 0x0800U) != 0;
    bool is_read = (cmd_reg & 0x1000U) != 0;
    /* Note: Stage-1 boot_load_sdram_image sends MMC SWITCH CMD6 as 0x0546 (arg=0x03B90100) */
    bool is_mmc_switch = (cmd == 6U) && ((arg >> 24) == 0x03U);
    bool is_app = s->sdhi[ch].app_cmd || (((cmd_reg & 0x0040U) != 0) && !is_mmc_switch);

    s->sdhi[ch].cmd = cmd_reg;
    s->sdhi[ch].app_cmd = false;
    s->sdhi[ch].xfer_active = false;

    /* Empty slot (e.g. microSD ch0): CMD0 completes, other cmds report RSP_TO */
    if (!s->sdhi[ch].present) {
        if (cmd == 0) {
            s->sdhi[ch].info1 |= 0x0001U; /* CMD_RSP_END */
        } else {
            s->sdhi[ch].info2 |= 0x0040U; /* RSP_TO */
        }
        dm5_sdhi_update_irq(s, ch);
        return;
    }

    if (is_app) {
        if (ch == 0) {
            /* microSD (SDHC) ACMD handling */
            switch (cmd) {
            case 6:  /* ACMD6 SET_BUS_WIDTH */
            case 42: /* ACMD42 SET_CLR_CARD_DETECT */
                dm5_sdhi_set_resp32(s, ch, 0x00000920U);
                break;
            case 41: /* ACMD41 SD_SEND_OP_COND -> Ready + CCS(SDHC) + 3.2-3.4V */
                s->sdhi[ch].is_hc = true;
                dm5_sdhi_set_resp32(s, ch, 0xC0FF8000U);
                break;
            case 51: /* ACMD51 SEND_SCR (8 bytes) */
                dm5_sdhi_set_resp32(s, ch, 0x00000920U);
                s->sdhi[ch].xfer_active = true;
                s->sdhi[ch].xfer_is_write = false;
                s->sdhi[ch].xfer_kind = 4;
                s->sdhi[ch].blk_rem = 1;
                s->sdhi[ch].blk_size = 8;
                dm5_sdhi_load_block(s, ch);
                s->sdhi[ch].info2 |= 0x0100U; /* BRE */
                break;
            case 13: /* ACMD13 SD_STATUS (64 bytes) */
                dm5_sdhi_set_resp32(s, ch, 0x00000920U);
                s->sdhi[ch].xfer_active = true;
                s->sdhi[ch].xfer_is_write = false;
                s->sdhi[ch].xfer_kind = 3;
                s->sdhi[ch].blk_rem = 1;
                s->sdhi[ch].buf_pos = 0;
                s->sdhi[ch].buf_len = 64;
                memset(s->sdhi[ch].blk_buf, 0, 64);
                s->sdhi[ch].info2 |= 0x0100U; /* BRE */
                break;
            default:
                dm5_sdhi_set_resp32(s, ch, 0x00000920U);
                break;
            }
            s->sdhi[ch].info1 |= 0x0001U; /* CMD_RSP_END */
            dm5_sdhi_update_irq(s, ch);
            return;
        }
        /* eMMC rejects SD ACMDs (ACMD41 etc.) with timeout so driver falls back to MMC CMD1 */
        s->sdhi[ch].info2 |= 0x0040U;
        dm5_sdhi_update_irq(s, ch);
        return;
    }

    switch (cmd) {
    case 0: /* GO_IDLE_STATE */
        s->sdhi[ch].rca = 0;
        break;
    case 1: /* MMC SEND_OP_COND -> Ready + Sector Mode (HC) + 2.7-3.6V */
        s->sdhi[ch].is_hc = true;
        dm5_sdhi_set_resp32(s, ch, 0xC0FF8080U);
        break;
    case 2: { /* ALL_SEND_CID */
        static const uint8_t cid_mmc[16] = {
            0x15, 0x01, 0x00, 'D', 'M', '5', 'M', 'M',
            'C',  0x10, 0x12, 0x34, 0x56, 0x78, 0x91, 0x01
        };
        static const uint8_t cid_sd[16] = {
            0x03, 'S', 'D', 'D', 'M', '5', 'S', 'D',
            0x10, 0x12, 0x34, 0x56, 0x78, 0x00, 0xA1, 0x01
        };
        dm5_sdhi_set_resp128(s, ch, (ch == 0) ? cid_sd : cid_mmc);
        break;
    }
    case 3: /* MMC SET_RELATIVE_ADDR or SD SEND_RELATIVE_ADDR */
        if (ch == 0) {
            s->sdhi[ch].rca = 0x1234U;
            dm5_sdhi_set_resp32(s, ch, ((uint32_t)s->sdhi[ch].rca << 16) | 0x0500U);
        } else {
            s->sdhi[ch].rca = (uint16_t)(arg >> 16);
            dm5_sdhi_set_resp32(s, ch, 0x00000500U); /* IDENT -> STBY */
        }
        break;
    case 6: /* MMC SWITCH or SD SWITCH_FUNC (has_data=1, 64B) */
        dm5_sdhi_set_resp32(s, ch, 0x00000900U); /* TRAN | READY */
        if (ch == 0 && has_data) {
            s->sdhi[ch].xfer_active = true;
            s->sdhi[ch].xfer_is_write = false;
            s->sdhi[ch].xfer_kind = 5;
            s->sdhi[ch].blk_rem = 1;
            s->sdhi[ch].blk_size = 64;
            dm5_sdhi_load_block(s, ch);
            s->sdhi[ch].info2 |= 0x0100U; /* BRE */
        }
        break;
    case 7: /* SELECT_CARD */
        dm5_sdhi_set_resp32(s, ch, 0x00000700U);
        break;
    case 8: /* MMC SEND_EXT_CSD (has_data=1) or SD SEND_IF_COND (has_data=0) */
        if (!has_data) {
            if (ch == 0) {
                /* SD v2.0 CMD8 SEND_IF_COND: echo check pattern & VHS */
                dm5_sdhi_set_resp32(s, ch, arg & 0xFFFU);
                break;
            }
            /* SD CMD8 rejected on eMMC -> timeout so driver probes MMC CMD1 */
            s->sdhi[ch].info2 |= 0x0040U;
            dm5_sdhi_update_irq(s, ch);
            return;
        }
        dm5_sdhi_set_resp32(s, ch, 0x00000900U);
        s->sdhi[ch].xfer_active = true;
        s->sdhi[ch].xfer_is_write = false;
        s->sdhi[ch].xfer_kind = 1; /* EXT_CSD */
        s->sdhi[ch].blk_rem = 1;
        dm5_sdhi_load_block(s, ch);
        s->sdhi[ch].info2 |= 0x0100U; /* BRE */
        break;
    case 9: { /* SEND_CSD */
        if (ch == 0) {
            /* SD CSD Version 2.0 (SDHC): capacity = (C_SIZE + 1) * 512 KiB = (C_SIZE + 1) * 1024 sectors */
            uint32_t nsec = s->sd_total_sectors ? s->sd_total_sectors : (32U * 2048U);
            uint32_t c_size = (nsec >= 1024U) ? ((nsec / 1024U) - 1U) : 0U;
            uint8_t csd_sd[16] = {
                0x40, 0x0E, 0x00, 0x32, 0x5B, 0x59, 0x00,
                (uint8_t)((c_size >> 16) & 0x3FU),
                (uint8_t)((c_size >> 8) & 0xFFU),
                (uint8_t)(c_size & 0xFFU),
                0x7F, 0x80, 0x0A, 0x40, 0x00, 0x01
            };
            dm5_sdhi_set_resp128(s, ch, csd_sd);
        } else {
            static const uint8_t csd_mmc[16] = {
                0xD0, 0x27, 0x01, 0x32, 0x0F, 0x59, 0x03, 0xFF,
                0xF6, 0xDB, 0xFF, 0xEF, 0x8E, 0x40, 0x40, 0x01
            };
            dm5_sdhi_set_resp128(s, ch, csd_mmc);
        }
        break;
    }
    case 12: /* STOP_TRANSMISSION */
    case 13: /* SEND_STATUS */
    case 16: /* SET_BLOCKLEN */
    case 23: /* SET_BLOCK_COUNT */
        dm5_sdhi_set_resp32(s, ch, 0x00000900U);
        break;
    case 14: /* MMC BUSTEST_R */
        dm5_sdhi_set_resp32(s, ch, 0x00000900U);
        s->sdhi[ch].xfer_active = true;
        s->sdhi[ch].xfer_is_write = false;
        s->sdhi[ch].xfer_kind = 2;
        s->sdhi[ch].blk_rem = 1;
        dm5_sdhi_load_block(s, ch);
        s->sdhi[ch].info2 |= 0x0100U; /* BRE */
        break;
    case 19: /* MMC BUSTEST_W */
        dm5_sdhi_set_resp32(s, ch, 0x00000900U);
        s->sdhi[ch].xfer_active = true;
        s->sdhi[ch].xfer_is_write = true;
        s->sdhi[ch].xfer_kind = 2;
        s->sdhi[ch].blk_rem = 1;
        s->sdhi[ch].buf_pos = 0;
        s->sdhi[ch].buf_len = s->sdhi[ch].blk_size ? s->sdhi[ch].blk_size : 8;
        s->sdhi[ch].info2 |= 0x0200U; /* BWE */
        break;
    case 17: /* READ_SINGLE_BLOCK */
    case 18: /* READ_MULTIPLE_BLOCK */
        dm5_sdhi_set_resp32(s, ch, 0x00000900U);
        s->sdhi[ch].xfer_active = true;
        s->sdhi[ch].xfer_is_write = false;
        s->sdhi[ch].xfer_kind = 0;
        s->sdhi[ch].cur_lba = s->sdhi[ch].is_hc ? arg : (arg / 512U);
        s->sdhi[ch].blk_rem = (cmd == 17) ? 1U : (s->sdhi[ch].seccnt ? s->sdhi[ch].seccnt : 1U);
        dm5_sdhi_load_block(s, ch);
        s->sdhi[ch].info2 |= 0x0100U; /* BRE */
        break;
    case 24: /* WRITE_BLOCK */
    case 25: /* WRITE_MULTIPLE_BLOCK */
        dm5_sdhi_set_resp32(s, ch, 0x00000900U);
        s->sdhi[ch].xfer_active = true;
        s->sdhi[ch].xfer_is_write = true;
        s->sdhi[ch].xfer_kind = 0;
        s->sdhi[ch].cur_lba = s->sdhi[ch].is_hc ? arg : (arg / 512U);
        s->sdhi[ch].blk_rem = (cmd == 24) ? 1U : (s->sdhi[ch].seccnt ? s->sdhi[ch].seccnt : 1U);
        s->sdhi[ch].buf_pos = 0;
        s->sdhi[ch].buf_len = 512;
        s->sdhi[ch].info2 |= 0x0200U; /* BWE */
        break;
    case 55: /* APP_CMD -> accepted on microSD (ch0), rejected on eMMC (ch1) */
        if (ch == 0) {
            s->sdhi[ch].app_cmd = true;
            dm5_sdhi_set_resp32(s, ch, 0x00000020U);
            break;
        }
        s->sdhi[ch].info2 |= 0x0040U;
        dm5_sdhi_update_irq(s, ch);
        return;
    default:
        dm5_sdhi_set_resp32(s, ch, 0x00000900U);
        if (has_data) {
            s->sdhi[ch].xfer_active = true;
            s->sdhi[ch].xfer_is_write = !is_read;
            s->sdhi[ch].xfer_kind = 3;
            s->sdhi[ch].blk_rem = s->sdhi[ch].seccnt ? s->sdhi[ch].seccnt : 1U;
            s->sdhi[ch].buf_pos = 0;
            s->sdhi[ch].buf_len = s->sdhi[ch].blk_size ? s->sdhi[ch].blk_size : 512;
            memset(s->sdhi[ch].blk_buf, 0, sizeof(s->sdhi[ch].blk_buf));
            s->sdhi[ch].info2 |= is_read ? 0x0100U : 0x0200U;
        }
        break;
    }

    s->sdhi[ch].info1 |= 0x0001U; /* CMD_RSP_END */
    dm5_sdhi_update_irq(s, ch);
}

static uint32_t dm5_sdhi_read(DM5State *s, int ch, uint32_t roff)
{
    switch (roff) {
    case 0x000: return s->sdhi[ch].cmd;
    case 0x008: return s->sdhi[ch].arg0;
    case 0x00C: return s->sdhi[ch].arg1;
    case 0x010: return s->sdhi[ch].stop;
    case 0x014: return s->sdhi[ch].seccnt;
    case 0x018: case 0x01C: case 0x020: case 0x024:
    case 0x028: case 0x02C: case 0x030: case 0x034:
        return s->sdhi[ch].rsp[(roff - 0x018U) >> 2];
    case 0x038:
        return s->sdhi[ch].info1 | (s->sdhi[ch].present ? 0x0020U : 0x0000U);
    case 0x03C:
        return s->sdhi[ch].info2 | 0x2080U; /* SCLKDIVEN | DAT0 idle HIGH */
    case 0x040: return s->sdhi[ch].info1_mask;
    case 0x044: return s->sdhi[ch].info2_mask;
    case 0x048: return s->sdhi[ch].clk_ctrl;
    case 0x04C: return s->sdhi[ch].blk_size;
    case 0x050: return s->sdhi[ch].option;
    case 0x060: { /* SD_BUF0 16-bit PIO read */
        uint16_t v = 0;
        if (s->sdhi[ch].xfer_active && !s->sdhi[ch].xfer_is_write) {
            if (s->sdhi[ch].buf_pos + 2 <= s->sdhi[ch].buf_len) {
                v = (uint16_t)s->sdhi[ch].blk_buf[s->sdhi[ch].buf_pos] |
                    ((uint16_t)s->sdhi[ch].blk_buf[s->sdhi[ch].buf_pos + 1] << 8);
                s->sdhi[ch].buf_pos += 2;
            }
            if (s->sdhi[ch].buf_pos >= s->sdhi[ch].buf_len) {
                s->sdhi[ch].cur_lba++;
                if (s->sdhi[ch].blk_rem > 0) {
                    s->sdhi[ch].blk_rem--;
                }
                if (s->sdhi[ch].blk_rem > 0) {
                    dm5_sdhi_load_block(s, ch);
                    s->sdhi[ch].info2 |= 0x0100U; /* BRE */
                } else {
                    s->sdhi[ch].xfer_active = false;
                    s->sdhi[ch].info1 |= 0x0004U; /* ACCESS_END */
                }
                dm5_sdhi_update_irq(s, ch);
            }
        }
        return v;
    }
    case 0x070: return s->sdhi[ch].soft_rst;
    case 0x1B0: return s->sdhi[ch].ext_mode;
    default:
        return GPOINTER_TO_UINT(g_hash_table_lookup(
            s->reg_store, GUINT_TO_POINTER((ch == 0 ? 0x50050000U : 0x50090000U) + roff)));
    }
}

static void dm5_sdhi_write(DM5State *s, int ch, uint32_t roff, uint32_t val)
{
    uint16_t v16 = (uint16_t)(val & 0xFFFFU);
    switch (roff) {
    case 0x000:
        dm5_sdhi_exec_cmd(s, ch, v16);
        return;
    case 0x008: s->sdhi[ch].arg0 = v16; return;
    case 0x00C: s->sdhi[ch].arg1 = v16; return;
    case 0x010: s->sdhi[ch].stop = v16; return;
    case 0x014: s->sdhi[ch].seccnt = v16; return;
    case 0x038: /* SD_INFO1 write-0-to-clear */
        s->sdhi[ch].info1 &= v16;
        dm5_sdhi_update_irq(s, ch);
        return;
    case 0x03C: /* SD_INFO2 write-0-to-clear */
        s->sdhi[ch].info2 &= v16;
        dm5_sdhi_update_irq(s, ch);
        return;
    case 0x040:
        s->sdhi[ch].info1_mask = v16;
        dm5_sdhi_update_irq(s, ch);
        return;
    case 0x044:
        s->sdhi[ch].info2_mask = v16;
        dm5_sdhi_update_irq(s, ch);
        return;
    case 0x048: s->sdhi[ch].clk_ctrl = v16; return;
    case 0x04C: s->sdhi[ch].blk_size = v16; return;
    case 0x050: s->sdhi[ch].option = v16; return;
    case 0x060: /* SD_BUF0 16-bit PIO write */
        if (s->sdhi[ch].xfer_active && s->sdhi[ch].xfer_is_write) {
            if (s->sdhi[ch].buf_pos + 2 <= s->sdhi[ch].buf_len) {
                s->sdhi[ch].blk_buf[s->sdhi[ch].buf_pos] = (uint8_t)(v16 & 0xFFU);
                s->sdhi[ch].blk_buf[s->sdhi[ch].buf_pos + 1] = (uint8_t)((v16 >> 8) & 0xFFU);
                s->sdhi[ch].buf_pos += 2;
            }
            if (s->sdhi[ch].buf_pos >= s->sdhi[ch].buf_len) {
                dm5_sdhi_commit_block(s, ch);
                s->sdhi[ch].cur_lba++;
                if (s->sdhi[ch].blk_rem > 0) {
                    s->sdhi[ch].blk_rem--;
                }
                if (s->sdhi[ch].blk_rem > 0) {
                    s->sdhi[ch].buf_pos = 0;
                    s->sdhi[ch].info2 |= 0x0200U; /* BWE */
                } else {
                    s->sdhi[ch].xfer_active = false;
                    s->sdhi[ch].info1 |= 0x0004U; /* ACCESS_END */
                }
                dm5_sdhi_update_irq(s, ch);
            }
        }
        return;
    case 0x070:
        s->sdhi[ch].soft_rst = v16;
        return;
    case 0x1B0:
        s->sdhi[ch].ext_mode = v16;
        return;
    case 0x1C0:
        if ((v16 & 1U) == 0) {
            s->sdhi[ch].info1 = 0;
            s->sdhi[ch].info2 = 0;
            s->sdhi[ch].xfer_active = false;
            dm5_sdhi_update_irq(s, ch);
        }
        return;
    default:
        g_hash_table_insert(s->reg_store,
            GUINT_TO_POINTER((ch == 0 ? 0x50050000U : 0x50090000U) + roff),
            GUINT_TO_POINTER(val));
        return;
    }
}

/* -------------------- EM1-D512 DMAC (0x40090000, IRQ 37) -------------------- */

static const struct { uint8_t grp; uint8_t sub; } dm5_dmac_map[30] = {
    {0, 0}, {0, 1}, {0, 2}, {0, 3},
    {2, 0}, {2, 1}, {2, 2}, {2, 3}, {2, 4}, {2, 5}, {2, 7},
    {2, 9}, {2, 10}, {2, 11}, {2, 12}, {2, 13}, {2, 14},
    {3, 0}, {3, 1}, {3, 2}, {3, 3}, {3, 4}, {3, 5}, {3, 7},
    {3, 9}, {3, 10}, {3, 11}, {3, 12}, {3, 13}, {3, 14},
};

static int dm5_dmac_find_ch(int grp, int sub)
{
    for (int i = 0; i < 30; i++) {
        if (dm5_dmac_map[i].grp == grp && dm5_dmac_map[i].sub == sub) {
            return i;
        }
    }
    return -1;
}

static void dm5_pcm_tx_start_head(DM5State *s)
{
    if (s->pcm_tx_q_count <= 0) {
        return;
    }
    DM5PcmDmaSlot *slot = &s->pcm_tx_q[0];
    if (slot->len > 0 && slot->len <= 65536U) {
        g_autofree uint8_t *tmp = g_malloc(slot->len);
        address_space_read(&address_space_memory, slot->src,
                           MEMTXATTRS_UNSPECIFIED, tmp, slot->len);
        dm5_audio_push(s, tmp, slot->len);
    }
    uint32_t sr = s->audio_sample_rate ? s->audio_sample_rate : 44100U;
    uint32_t bpf = (s->audio_channels ? s->audio_channels : 2U) * 2U;
    uint32_t frames = slot->len / bpf;
    if (frames == 0) {
        frames = 1;
    }
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    if (s->pcm_tx_base_ns == 0 || (now - s->pcm_tx_last_done_ns) > 200000000LL) {
        s->pcm_tx_base_ns = now;
        s->pcm_tx_frames = 0;
    }
    s->pcm_tx_frames += frames;
    int64_t target_ns = s->pcm_tx_base_ns + (int64_t)((s->pcm_tx_frames * 1000000000ULL) / sr);
    if (target_ns < now - 100000000LL) {
        s->pcm_tx_base_ns = now;
        s->pcm_tx_frames = frames;
        target_ns = now + (int64_t)(((uint64_t)frames * 1000000000ULL) / sr);
    }
    timer_mod(s->pcm_tx_timer, target_ns);
}

static void dm5_pcm_rx_start_head(DM5State *s)
{
    if (s->pcm_rx_q_count <= 0) {
        return;
    }
    DM5PcmDmaSlot *slot = &s->pcm_rx_q[0];
    if (slot->len > 0 && slot->len <= 65536U) {
        g_autofree uint8_t *zeros = g_malloc0(slot->len);
        address_space_write(&address_space_memory, slot->dst,
                            MEMTXATTRS_UNSPECIFIED, zeros, slot->len);
    }
    uint32_t sr = s->audio_sample_rate ? s->audio_sample_rate : 44100U;
    uint32_t bpf = (s->audio_channels ? s->audio_channels : 2U) * 2U;
    uint32_t frames = slot->len / bpf;
    if (frames == 0) {
        frames = 1;
    }
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    if (s->pcm_rx_base_ns == 0 || (now - s->pcm_rx_last_done_ns) > 200000000LL) {
        s->pcm_rx_base_ns = now;
        s->pcm_rx_frames = 0;
    }
    s->pcm_rx_frames += frames;
    int64_t target_ns = s->pcm_rx_base_ns + (int64_t)((s->pcm_rx_frames * 1000000000ULL) / sr);
    if (target_ns < now - 100000000LL) {
        s->pcm_rx_base_ns = now;
        s->pcm_rx_frames = frames;
        target_ns = now + (int64_t)(((uint64_t)frames * 1000000000ULL) / sr);
    }
    timer_mod(s->pcm_rx_timer, target_ns);
}

static void dm5_pcm_tx_dma_cb(void *opaque)
{
    DM5State *s = opaque;
    if (s->pcm_tx_q_count <= 0) {
        return;
    }
    s->pcm_tx_last_done_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int ch = s->pcm_tx_q[0].ch;
    s->pcm_tx_q_count--;
    if (s->pcm_tx_q_count > 0) {
        s->pcm_tx_q[0] = s->pcm_tx_q[1];
        dm5_pcm_tx_start_head(s);
    }
    if (ch >= 0 && ch < 30) {
        s->dmac_int_sts[ch] = 0x10U;
        s->dmac_global_int |= (1U << ch);
        dm5_aint_set_irq(s, 37, 1);
    }
}

static void dm5_pcm_rx_dma_cb(void *opaque)
{
    DM5State *s = opaque;
    if (s->pcm_rx_q_count <= 0) {
        return;
    }
    s->pcm_rx_last_done_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int ch = s->pcm_rx_q[0].ch;
    s->pcm_rx_q_count--;
    if (s->pcm_rx_q_count > 0) {
        s->pcm_rx_q[0] = s->pcm_rx_q[1];
        dm5_pcm_rx_start_head(s);
    }
    if (ch >= 0 && ch < 30) {
        s->dmac_int_sts[ch] = 0x10U;
        s->dmac_global_int |= (1U << ch);
        dm5_aint_set_irq(s, 37, 1);
    }
}

static void dm5_dmac_exec(DM5State *s, int ch)
{
    uint32_t src = s->dmac_src[ch];
    uint32_t dst = s->dmac_dst[ch];
    uint32_t len = s->dmac_len[ch];

    if ((src == 0x50090300U || src == 0x50050300U) && len > 0) {
        /* SDHI -> RAM DMA read */
        int sd_ch = (src == 0x50090300U) ? 1 : 0;
        uint32_t done = 0;
        while (done < len && s->sdhi[sd_ch].xfer_active && !s->sdhi[sd_ch].xfer_is_write) {
            uint32_t avail = s->sdhi[sd_ch].buf_len - s->sdhi[sd_ch].buf_pos;
            uint32_t chunk = (len - done < avail) ? (len - done) : avail;
            address_space_write(&address_space_memory, dst + done,
                                MEMTXATTRS_UNSPECIFIED,
                                s->sdhi[sd_ch].blk_buf + s->sdhi[sd_ch].buf_pos, chunk);
            s->sdhi[sd_ch].buf_pos += chunk;
            done += chunk;
            if (s->sdhi[sd_ch].buf_pos >= s->sdhi[sd_ch].buf_len) {
                s->sdhi[sd_ch].cur_lba++;
                if (s->sdhi[sd_ch].blk_rem > 0) {
                    s->sdhi[sd_ch].blk_rem--;
                }
                if (s->sdhi[sd_ch].blk_rem > 0) {
                    dm5_sdhi_load_block(s, sd_ch);
                } else {
                    s->sdhi[sd_ch].xfer_active = false;
                    s->sdhi[sd_ch].info1 |= 0x0004U; /* ACCESS_END */
                }
            }
        }
        if (s->sdhi[sd_ch].xfer_active && s->sdhi[sd_ch].blk_rem > 0) {
            s->sdhi[sd_ch].info2 |= 0x0100U; /* BRE for next PIO/DMA chunk */
        }
        dm5_sdhi_update_irq(s, sd_ch);
    } else if ((dst == 0x50090300U || dst == 0x50050300U) && len > 0) {
        /* RAM -> SDHI DMA write */
        int sd_ch = (dst == 0x50090300U) ? 1 : 0;
        uint32_t done = 0;
        while (done < len && s->sdhi[sd_ch].xfer_active && s->sdhi[sd_ch].xfer_is_write) {
            uint32_t avail = s->sdhi[sd_ch].buf_len - s->sdhi[sd_ch].buf_pos;
            uint32_t chunk = (len - done < avail) ? (len - done) : avail;
            address_space_read(&address_space_memory, src + done,
                               MEMTXATTRS_UNSPECIFIED,
                               s->sdhi[sd_ch].blk_buf + s->sdhi[sd_ch].buf_pos, chunk);
            s->sdhi[sd_ch].buf_pos += chunk;
            done += chunk;
            if (s->sdhi[sd_ch].buf_pos >= s->sdhi[sd_ch].buf_len) {
                dm5_sdhi_commit_block(s, sd_ch);
                s->sdhi[sd_ch].cur_lba++;
                if (s->sdhi[sd_ch].blk_rem > 0) {
                    s->sdhi[sd_ch].blk_rem--;
                }
                if (s->sdhi[sd_ch].blk_rem > 0) {
                    s->sdhi[sd_ch].buf_pos = 0;
                } else {
                    s->sdhi[sd_ch].xfer_active = false;
                    s->sdhi[sd_ch].info1 |= 0x0004U; /* ACCESS_END */
                }
            }
        }
        if (s->sdhi[sd_ch].xfer_active && s->sdhi[sd_ch].blk_rem > 0) {
            s->sdhi[sd_ch].info2 |= 0x0200U; /* BWE for next PIO/DMA chunk */
        }
        dm5_sdhi_update_irq(s, sd_ch);
    } else if (dst >= 0x400D0000U && dst < 0x400D1000U && len > 0 && len <= 65536U) {
        /* RAM -> PCM0 TX audio DMA: 2-deep hardware queue paced at real-time sample rate */
        if (s->pcm_tx_q_count < 2) {
            DM5PcmDmaSlot *slot = &s->pcm_tx_q[s->pcm_tx_q_count++];
            slot->ch = ch;
            slot->src = src;
            slot->dst = dst;
            slot->len = len;
            if (s->pcm_tx_q_count == 1) {
                dm5_pcm_tx_start_head(s);
            }
        }
        return;
    } else if (src >= 0x400D0000U && src < 0x400D1000U && len > 0 && len <= 65536U) {
        /* PCM0 RX mic capture DMA: 2-deep hardware queue paced at real-time sample rate */
        if (s->pcm_rx_q_count < 2) {
            DM5PcmDmaSlot *slot = &s->pcm_rx_q[s->pcm_rx_q_count++];
            slot->ch = ch;
            slot->src = src;
            slot->dst = dst;
            slot->len = len;
            if (s->pcm_rx_q_count == 1) {
                dm5_pcm_rx_start_head(s);
            }
        }
        return;
    } else if (src >= DM5_SDRAM_BASE && src < DM5_SDRAM_BASE + DM5_SDRAM_SIZE &&
               dst >= DM5_SDRAM_BASE && dst < DM5_SDRAM_BASE + DM5_SDRAM_SIZE &&
               len > 0 && len <= (4 * 1024 * 1024)) {
        /* Mem-to-Mem DMA */
        g_autofree uint8_t *tmp = g_malloc(len);
        address_space_read(&address_space_memory, src, MEMTXATTRS_UNSPECIFIED, tmp, len);
        address_space_write(&address_space_memory, dst, MEMTXATTRS_UNSPECIFIED, tmp, len);
    }

    /* Signal normal transfer complete (bit 0x10 -> 0x1000 on grp2, 0x100000 on grp3) */
    s->dmac_int_sts[ch] = 0x10U;
    s->dmac_global_int |= (1U << ch);
    dm5_aint_set_irq(s, 37, 1);
}

static uint32_t dm5_dmac_read(DM5State *s, uint32_t addr)
{
    uint32_t off = addr - 0x40090000U;
    if (off == 0x8100U) {
        return s->dmac_global_int;
    }
    int grp = off / 0x2000U;
    uint32_t goff = off % 0x2000U;
    if (goff == 0x0004U) {
        /* CH_STATUS: bits 0..15 = active, bits 16..31 = 2-deep queue full */
        uint32_t st = 0;
        if (s->pcm_tx_q_count >= 1) {
            int ch = s->pcm_tx_q[0].ch;
            if (ch >= 0 && ch < 30 && dm5_dmac_map[ch].grp == grp) {
                uint8_t sub = dm5_dmac_map[ch].sub;
                st |= (1U << sub);
                if (s->pcm_tx_q_count >= 2) {
                    st |= (1U << (sub + 16));
                }
            }
        }
        if (s->pcm_rx_q_count >= 1) {
            int ch = s->pcm_rx_q[0].ch;
            if (ch >= 0 && ch < 30 && dm5_dmac_map[ch].grp == grp) {
                uint8_t sub = dm5_dmac_map[ch].sub;
                st |= (1U << sub);
                if (s->pcm_rx_q_count >= 2) {
                    st |= (1U << (sub + 16));
                }
            }
        }
        return st;
    }
    if (goff >= 0x0100U && goff < 0x0200U && (goff & 0x1FU) == 0x00U) {
        /* INT_STATUS word for 4 sub-channels starting at base_sub */
        int base_sub = (int)(((goff - 0x0100U) >> 5) * 4);
        uint32_t res = 0;
        for (int i = 0; i < 4; i++) {
            int ch = dm5_dmac_find_ch(grp, base_sub + i);
            if (ch >= 0) {
                res |= (s->dmac_int_sts[ch] & 0xFFU) << (i * 8);
            }
        }
        return res;
    }
    if (goff >= 0x0100U && goff < 0x0200U && (goff & 0x1FU) == 0x08U) {
        int base_sub = (int)(((goff - 0x0100U) >> 5) * 4);
        uint32_t res = 0;
        for (int i = 0; i < 4; i++) {
            int ch = dm5_dmac_find_ch(grp, base_sub + i);
            if (ch >= 0) {
                res |= (s->dmac_int_en[ch] & 0xFFU) << (i * 8);
            }
        }
        return res;
    }
    return GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr)));
}

static void dm5_dmac_write(DM5State *s, uint32_t addr, uint32_t val)
{
    uint32_t off = addr - 0x40090000U;
    int grp = off / 0x2000U;
    uint32_t goff = off % 0x2000U;

    if (goff == 0x0000U) {
        /* CH_START: execute each bit set in val */
        for (int sub = 0; sub < 16; sub++) {
            if (val & (1U << sub)) {
                int ch = dm5_dmac_find_ch(grp, sub);
                if (ch >= 0) {
                    dm5_dmac_exec(s, ch);
                }
            }
        }
        return;
    }
    if (goff == 0x0008U) {
        /* CH_STOP */
        for (int sub = 0; sub < 16; sub++) {
            if (val & (1U << sub)) {
                int ch = dm5_dmac_find_ch(grp, sub);
                if (ch >= 0) {
                    if (s->pcm_tx_q_count > 0 && s->pcm_tx_q[0].ch == ch) {
                        s->pcm_tx_q_count = 0;
                        s->pcm_tx_base_ns = 0;
                        s->pcm_tx_frames = 0;
                        timer_del(s->pcm_tx_timer);
                    }
                    if (s->pcm_rx_q_count > 0 && s->pcm_rx_q[0].ch == ch) {
                        s->pcm_rx_q_count = 0;
                        s->pcm_rx_base_ns = 0;
                        s->pcm_rx_frames = 0;
                        timer_del(s->pcm_rx_timer);
                    }
                    s->dmac_int_sts[ch] = 0;
                    s->dmac_global_int &= ~(1U << ch);
                }
            }
        }
        dm5_aint_set_irq(s, 37, s->dmac_global_int != 0 ? 1 : 0);
        return;
    }
    if (goff >= 0x0100U && goff < 0x0200U) {
        int base_sub = (int)(((goff - 0x0100U) >> 5) * 4);
        uint32_t roff = goff & 0x1FU;
        for (int i = 0; i < 4; i++) {
            uint8_t b = (uint8_t)((val >> (i * 8)) & 0xFFU);
            int ch = dm5_dmac_find_ch(grp, base_sub + i);
            if (ch < 0 || b == 0) {
                continue;
            }
            if (roff == 0x08U) {
                s->dmac_int_en[ch] |= b;
            } else if (roff == 0x0CU) {
                s->dmac_int_en[ch] &= ~b;
            } else if (roff == 0x10U) {
                s->dmac_int_sts[ch] &= ~b;
                if (s->dmac_int_sts[ch] == 0) {
                    s->dmac_global_int &= ~(1U << ch);
                }
            }
        }
        if (roff == 0x10U) {
            dm5_aint_set_irq(s, 37, s->dmac_global_int != 0 ? 1 : 0);
        }
        return;
    }
    if (goff >= 0x1000U && goff < 0x2000U) {
        int sub = (int)((goff - 0x1000U) >> 8);
        uint32_t roff = goff & 0xFFU;
        int ch = dm5_dmac_find_ch(grp, sub);
        if (ch >= 0) {
            if (roff == 0x00U) s->dmac_src[ch] = val;
            else if (roff == 0x20U) s->dmac_dst[ch] = val;
            else if (roff == 0x40U) s->dmac_len[ch] = val;
            else if (roff == 0x50U) s->dmac_mode[ch] = val;
        }
    }
    g_hash_table_insert(s->reg_store, GUINT_TO_POINTER(addr), GUINT_TO_POINTER(val));
}

/* -------------------- LS-100 I2C slave models --------------------
 * Evidence (LS-100 Ver.1.40 binary, REPORT-LS100-CODEC):
 *  - ADAU1761 codec: I2C0 slave 0x38, 16-bit register subaddress
 *    (codec wrapper FUN_3004087e; set_clk* writes 0x4000 / 0x4002 PLL
 *    6-byte / 0x4015 / 0x4017 / 0x40EB / 0x40F8 with a fixed delay,
 *    no lock polling; the codec is never read by the firmware).
 *  - Ricoh R2023 RTC: I2C1 slave 0x32, second byte is a 4-bit register
 *    pointer in the high nibble (FUN_3006a21e), auto-increment, wrap
 *    0xF -> 0. Regs 0..6 = sec/min/hour/dow/dom/month/year BCD.
 *  - Slave 0x09 on I2C0 (audio-path enable bits, reg 0x11 RMW) is a
 *    plain 8-bit register device; the generic store models it.
 * DM-5 board behaviour is unchanged: both models are LS-100-gated. */

static bool dm5_i2c_is_adau1761(DM5State *s, int ch)
{
    return s->board == &olympus_ls100_board && ch == 0 &&
           s->i2c_slave[ch] == 0x38;
}

static bool dm5_i2c_is_r2023(DM5State *s, int ch)
{
    return s->board == &olympus_ls100_board && ch == 1 &&
           s->i2c_slave[ch] == 0x32;
}

static uint32_t dm5_i2c_key(int ch, uint8_t slave, uint32_t reg)
{
    return ((uint32_t)ch << 24) | ((uint32_t)slave << 16) | reg;
}

static uint8_t dm5_bcd(int v)
{
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

static int dm5_unbcd(uint8_t v)
{
    return ((v >> 4) & 0xF) * 10 + (v & 0xF);
}

static bool dm5_bcd_valid(uint8_t v)
{
    return ((v >> 4) & 0xF) <= 9 && (v & 0xF) <= 9;
}

static void dm5_r2023_now(DM5State *s, struct tm *tm)
{
    int64_t elapsed = (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) -
                       s->rtc_base_virt_ns) / 1000000000LL;
    time_t t = (time_t)(s->rtc_base_host + elapsed);
    localtime_r(&t, tm);
}

static uint8_t dm5_r2023_read(DM5State *s, int reg)
{
    struct tm tm;
    if (reg == 15) {
        /* Status reg bit1: oscillation/validity flag. FUN_3006a5da
         * tests (reg15 & 2) != 0 for "time valid". The emulated
         * oscillator is always running. (The firmware's 2012-01-01
         * RTC re-init write sequence at boot runs regardless of the
         * seeded date -- tested 2012/2019/2026 -- so it is not a
         * validity rejection.) */
        return s->rtc_regs[reg] | 0x02U;
    }
    if (reg >= 7) {
        return s->rtc_regs[reg];
    }
    if (s->rtc_stage_mask & (1U << reg)) {
        return s->rtc_stage[reg];
    }
    dm5_r2023_now(s, &tm);
    switch (reg) {
    case 0: return dm5_bcd(tm.tm_sec);
    case 1: return dm5_bcd(tm.tm_min);
    case 2: return dm5_bcd(tm.tm_hour);
    case 3: return (uint8_t)(tm.tm_wday & 7);
    case 4: return dm5_bcd(tm.tm_mday);
    case 5: return dm5_bcd(tm.tm_mon + 1);
    default: return dm5_bcd((tm.tm_year + 1900) % 100);
    }
}

/* Time fields are staged in a register file, like the real chip:
 * writes land in rtc_stage and are only converted to the ticking
 * clock once they form a valid date. Converting per byte lets
 * mktime normalise an intermediate date (writing May 31 from
 * April 15 passes through April 31 -> May 1, losing the day;
 * Feb 29 from a non-leap year similarly), and the firmware writes
 * one register per I2C segment, so staging must persist across
 * segments, not just within one. While the staged date is invalid
 * reads return the staged registers, as the chip would. Untouched
 * fields keep their current values, so partial writes preserve
 * the rest of the clock. */
static bool dm5_r2023_stage_valid(DM5State *s, struct tm *tm)
{
    static const int days_in_month[12] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    int year, dim;
    (void)s;
    if (tm->tm_sec < 0 || tm->tm_sec > 59 ||
        tm->tm_min < 0 || tm->tm_min > 59 ||
        tm->tm_hour < 0 || tm->tm_hour > 23 ||
        tm->tm_mon < 0 || tm->tm_mon > 11 ||
        tm->tm_year < 0) {
        return false; /* raw invalid BCD / range: never index or wrap */
    }
    year = tm->tm_year + 1900;
    dim = days_in_month[tm->tm_mon];
    if (tm->tm_mon == 1 &&
        ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0)) {
        dim = 29;
    }
    return tm->tm_mday >= 1 && tm->tm_mday <= dim;
}

static void dm5_r2023_write(DM5State *s, int reg, uint8_t val)
{
    struct tm tm;
    int r;
    if (reg >= 7) {
        s->rtc_regs[reg] = val;
        return;
    }
    if (!s->rtc_stage_mask) {
        /* Seed untouched fields from the running clock. */
        dm5_r2023_now(s, &tm);
        s->rtc_stage[0] = dm5_bcd(tm.tm_sec);
        s->rtc_stage[1] = dm5_bcd(tm.tm_min);
        s->rtc_stage[2] = dm5_bcd(tm.tm_hour);
        s->rtc_stage[3] = (uint8_t)(tm.tm_wday & 7);
        s->rtc_stage[4] = dm5_bcd(tm.tm_mday);
        s->rtc_stage[5] = dm5_bcd(tm.tm_mon + 1);
        s->rtc_stage[6] = dm5_bcd((tm.tm_year + 1900) % 100);
    }
    s->rtc_stage[reg] = val;
    s->rtc_stage_mask |= (uint8_t)(1U << reg);

    /* Untouched fields take the running clock's current values. */
    dm5_r2023_now(s, &tm);
    for (r = 0; r < 7; r++) {
        uint8_t v = s->rtc_stage[r];
        if (!(s->rtc_stage_mask & (1U << r))) {
            continue;
        }
        switch (r) {
        case 0: {
            int sec = dm5_unbcd(v);
            tm.tm_sec = (dm5_bcd_valid(v) && sec <= 59) ? sec : -1;
            break;
        }
        case 1: {
            int min = dm5_unbcd(v);
            tm.tm_min = (dm5_bcd_valid(v) && min <= 59) ? min : -1;
            break;
        }
        case 2: {
            int hour = dm5_unbcd(v);
            tm.tm_hour = (dm5_bcd_valid(v) && hour <= 23) ? hour : -1;
            break;
        }
        case 3: break; /* day-of-week follows the date */
        case 4: {
            int mday = dm5_unbcd(v);
            tm.tm_mday = (dm5_bcd_valid(v) && mday >= 1 && mday <= 31)
                ? mday : -1;
            break;
        }
        case 5: {
            uint8_t mv = v & 0x1F;
            int month = dm5_unbcd(mv);
            /* Reject invalid BCD months outright: (0 - 1) % 12 is -1
             * in C, 13 would silently wrap to January, and malformed
             * BCD 0x0A..0x0C would decode as October..December. */
            tm.tm_mon = (dm5_bcd_valid(mv) && month >= 1 && month <= 12)
                ? month - 1 : -1;
            break;
        }
        default:
            tm.tm_year = dm5_bcd_valid(v) ? (100 + dm5_unbcd(v)) : -1;
            break; /* 20xx */
        }
    }
    if (!dm5_r2023_stage_valid(s, &tm)) {
        return; /* keep staging until the date is valid */
    }
    s->rtc_stage_mask = 0;
    tm.tm_isdst = -1;
    s->rtc_base_host = (int64_t)mktime(&tm);
    s->rtc_base_virt_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

/* ADAU1761 power-on defaults (datasheet register map, non-zero entries;
 * all other control registers default to 0x00). SigmaDSP program/param
 * RAM (0x0000..0x3FFF-ish) reads back as written, 0x00 if unwritten. */
static const struct { uint16_t reg; uint8_t val; } adau1761_defaults[] = {
    { 0x4003, 0xFD }, /* R1 PLL M[7:0] */
    { 0x4005, 0x0C }, /* R1 PLL N[7:0] */
    { 0x4006, 0x10 }, /* R1 PLL R/X/Type */
    { 0x4019, 0x10 }, /* R19 ADC control HPF */
    { 0x4023, 0x02 }, { 0x4024, 0x02 }, { 0x4025, 0x02 },
    { 0x4026, 0x02 }, { 0x4027, 0x02 }, /* R29..R33 output mute bits */
    { 0x402D, 0xAA }, /* R39 serial port pad drive */
    { 0x402F, 0xAA }, /* R40 control port pad drive */
    { 0x4031, 0x08 }, /* R42 jack detect pin */
    { 0x4036, 0x03 }, /* R67 dejitter control */
};

/* -------------------- 0x50000000 Peripherals (UART0..2, I2C0..1, SDHI0/eMMC) -------------------- */

static uint64_t dm5_periph50_read(void *opaque, hwaddr offset, unsigned size)
{
    DM5State *s = opaque;
    uint32_t addr = 0x50000000U + (uint32_t)offset;
    uint32_t val = 0;

    if (addr >= 0x50000000U && addr < 0x50001000U) {
        val = dm5_uart0_read(s, addr - 0x50000000U);
    } else if (addr >= 0x50010000U && addr < 0x50030000U) {
        /* UART1 / UART2: always report LSR THRE|TEMT ready */
        if ((addr & 0xFF) == 0x18) {
            val = 0x60;
        } else {
            val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr)));
        }
    } else if ((addr >= 0x50030000U && addr < 0x50031000U) ||
               (addr >= 0x50040000U && addr < 0x50041000U)) {
        /* EM1-D512 I2C: ch0 = 0x50040000 (IRQ 33), ch1 = 0x50030000 (IRQ 39) */
        int ch = (addr >= 0x50040000U) ? 0 : 1;
        uint32_t roff = addr & 0xFFFU;
        if (roff == 0x00) {
            val = s->i2c_rx[ch];
        } else if (roff == 0x08) {
            val = s->i2c_ctrl[ch];
        } else if (roff == 0x1C) {
            val = 0x400U; /* ACKD = ACK received */
        } else if (roff == 0x28) {
            val = 0x000U; /* BUS_BUSY = 0 (idle) */
        } else {
            val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr)));
        }
    } else if (addr >= 0x50050000U && addr < 0x50051000U) {
        val = dm5_sdhi_read(s, 0, addr - 0x50050000U);
    } else if (addr >= 0x50090000U && addr < 0x50091000U) {
        val = dm5_sdhi_read(s, 1, addr - 0x50090000U);
    } else if (addr >= 0xC0140200U && addr < 0xC0140220U) {
        val = s->chg_pinsel[(addr - 0xC0140200U) >> 2];
    } else if (addr >= 0xC0140300U && addr < 0xC0140340U) {
        val = s->chg_pull[(addr - 0xC0140300U) >> 2];
    } else {
        val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr)));
    }

    if (s->trace_mmio && !(addr == 0x50000018U)) {
        dm5_log_mmio(s, addr, val, size, false);
    }
    return val;
}

static void dm5_periph50_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    DM5State *s = opaque;
    uint32_t addr = 0x50000000U + (uint32_t)offset;
    uint32_t val = (uint32_t)value;

    if (s->trace_mmio && addr != 0x50000000U) {
        dm5_log_mmio(s, addr, val, size, true);
    }

    if (addr >= 0x50000000U && addr < 0x50001000U) {
        dm5_uart0_write(s, addr - 0x50000000U, val);
        return;
    }
    if ((addr >= 0x50030000U && addr < 0x50031000U) ||
        (addr >= 0x50040000U && addr < 0x50041000U)) {
        int ch = (addr >= 0x50040000U) ? 0 : 1;
        int irq = (ch == 0) ? 33 : 39;
        uint32_t roff = addr & 0xFFFU;
        if (roff == 0x08) { /* IIC_C */
            /* STOP/START/WREL command bits are self-clearing: they act
             * on the written value but do not read back, so firmware
             * read-modify-write sequences cannot re-trigger them. */
            s->i2c_ctrl[ch] = val & ~0x23U;
            if (val & 0x02U) { /* START / repeated START */
                dm5_bus_i2c_flush(s, ch);
                s->i2c_expect_addr[ch] = true;
            }
            if (val & 0x01U) { /* STOP */
                dm5_bus_i2c_flush(s, ch);
                s->i2c_expect_addr[ch] = true;
                s->i2c_have_reg[ch] = false;
            }
            if ((val & 0x20U) && s->i2c_is_read[ch]) { /* WREL: clock next read byte */
                if (dm5_i2c_is_adau1761(s, ch)) {
                    uint16_t reg = s->i2c_reg16[ch];
                    uint8_t v = (uint8_t)GPOINTER_TO_UINT(g_hash_table_lookup(
                        s->i2c_regs,
                        GUINT_TO_POINTER(dm5_i2c_key(ch, 0x38, reg))));
                    if (reg == 0x4007) {
                        /* R1 PLL control last byte: bit1 Lock is read-only
                         * status, bit0 PLLEN. Report locked when the PLL
                         * is enabled (firmware waits a fixed delay and
                         * never polls; this keeps readback truthful). */
                        v = (v & ~0x02U) | ((v & 0x01U) << 1);
                    }
                    s->i2c_rx[ch] = v;
                    s->i2c_reg16[ch]++;
                } else if (dm5_i2c_is_r2023(s, ch)) {
                    int reg = (s->i2c_reg[ch] >> 4) & 0xF;
                    s->i2c_rx[ch] = dm5_r2023_read(s, reg);
                    s->i2c_reg[ch] = (uint8_t)(((reg + 1) & 0xF) << 4);
                } else {
                    uint32_t key = dm5_i2c_key(ch, s->i2c_slave[ch],
                                               s->i2c_reg[ch]);
                    s->i2c_rx[ch] = (uint8_t)GPOINTER_TO_UINT(
                        g_hash_table_lookup(s->i2c_regs,
                                            GUINT_TO_POINTER(key)));
                    s->i2c_reg[ch]++;
                }
                dm5_bus_i2c_byte(s, ch, s->i2c_rx[ch]);
                dm5_aint_set_irq(s, irq, 1);
            }
        } else if (roff == 0x00) { /* IIC_D */
            uint8_t b = (uint8_t)(val & 0xFFU);
            if (s->i2c_expect_addr[ch]) {
                s->i2c_slave[ch] = b >> 1;
                s->i2c_is_read[ch] = (b & 1U) != 0;
                s->i2c_expect_addr[ch] = false;
                if (!s->i2c_is_read[ch]) {
                    s->i2c_have_reg[ch] = false;
                }
                s->i2c_sub_bytes[ch] = 0;
                s->bus_i2c_active[ch] = true;
                s->bus_i2c_read[ch] = s->i2c_is_read[ch];
                s->bus_i2c_slave[ch] = s->i2c_slave[ch];
                s->bus_i2c_pc[ch] = dm5_get_pc(s);
                s->bus_i2c_len[ch] = 0;
                s->bus_i2c_total[ch] = 0;
                s->bus_i2c_hash[ch] = 2166136261U;
            } else if (!s->i2c_is_read[ch]) {
                dm5_bus_i2c_byte(s, ch, b);
                if (dm5_i2c_is_adau1761(s, ch)) {
                    /* 16-bit subaddress, then data with auto-increment */
                    if (s->i2c_sub_bytes[ch] == 0) {
                        s->i2c_reg16[ch] = (uint16_t)(b << 8);
                        s->i2c_sub_bytes[ch] = 1;
                    } else if (s->i2c_sub_bytes[ch] == 1) {
                        s->i2c_reg16[ch] |= b;
                        s->i2c_sub_bytes[ch] = 2;
                    } else {
                        g_hash_table_insert(
                            s->i2c_regs,
                            GUINT_TO_POINTER(dm5_i2c_key(ch, 0x38,
                                                         s->i2c_reg16[ch])),
                            GUINT_TO_POINTER((uint32_t)b));
                        s->i2c_reg16[ch]++;
                    }
                } else if (!s->i2c_have_reg[ch]) {
                    s->i2c_reg[ch] = b;
                    s->i2c_have_reg[ch] = true;
                } else if (dm5_i2c_is_r2023(s, ch)) {
                    int reg = (s->i2c_reg[ch] >> 4) & 0xF;
                    dm5_r2023_write(s, reg, b);
                    s->i2c_reg[ch] = (uint8_t)(((reg + 1) & 0xF) << 4);
                } else {
                    uint32_t key = dm5_i2c_key(ch, s->i2c_slave[ch],
                                               s->i2c_reg[ch]);
                    g_hash_table_insert(s->i2c_regs, GUINT_TO_POINTER(key), GUINT_TO_POINTER((uint32_t)b));
                    s->i2c_reg[ch]++;
                }
            }
            dm5_aint_set_irq(s, irq, 1);
        }
        g_hash_table_insert(s->reg_store, GUINT_TO_POINTER(addr), GUINT_TO_POINTER(val));
        return;
    }
    if (addr >= 0x50050000U && addr < 0x50051000U) {
        dm5_sdhi_write(s, 0, addr - 0x50050000U, val);
        return;
    }
    if (addr >= 0x50090000U && addr < 0x50091000U) {
        dm5_sdhi_write(s, 1, addr - 0x50090000U, val);
        return;
    }
    g_hash_table_insert(s->reg_store, GUINT_TO_POINTER(addr), GUINT_TO_POINTER(val));
}

/* -------------------- 0x40000000 High-Speed Peripherals (DMAC, PCM, IMC, LCDC) -------------------- */

static uint64_t dm5_hs_read(void *opaque, hwaddr offset, unsigned size)
{
    DM5State *s = opaque;
    uint32_t addr = 0x40000000U + (uint32_t)offset;
    uint32_t val;

    if (addr >= 0x40090000U && addr < 0x400A0000U) {
        val = dm5_dmac_read(s, addr);
    } else if (addr >= 0x40130000U && addr < 0x40131000U) {
        uint32_t roff = addr & 0xFFFU;
        if (roff == 0x08) {
            val = 0x8040U;
        } else if (roff == 0x14) {
            val = s->spi_rx[2];
        } else {
            val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr)));
        }
    } else if (addr == 0x40260014U) {
        /* IMC_STATUS: bits 1:0 reflect running when LCDC_START (0x40270010) is set */
        val = s->lcd_enabled ? 1U : 0U;
    } else if (addr == 0x40270060U) {
        val = s->lcd_int_sts;
    } else if (addr == 0x40270068U) {
        val = s->lcd_int_en;
    } else if (addr >= 0xC0140200U && addr < 0xC0140220U) {
        val = s->chg_pinsel[(addr - 0xC0140200U) >> 2];
    } else if (addr >= 0xC0140300U && addr < 0xC0140340U) {
        val = s->chg_pull[(addr - 0xC0140300U) >> 2];
    } else {
        val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr)));
    }

    if (s->trace_mmio) {
        dm5_log_mmio(s, addr, val, size, false);
    }
    return val;
}

static void dm5_hs_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    DM5State *s = opaque;
    uint32_t addr = 0x40000000U + (uint32_t)offset;
    uint32_t val = (uint32_t)value;

    if (s->trace_mmio) {
        dm5_log_mmio(s, addr, val, size, true);
    }

    if (addr >= 0x40090000U && addr < 0x400A0000U) {
        dm5_dmac_write(s, addr, val);
        return;
    }

    if (addr >= 0x40130000U && addr < 0x40131000U) {
        uint32_t roff = addr & 0xFFFU;
        if (roff == 0x10) {
            s->spi_tx[2] = val;
            uint32_t reg_addr = (val >> 9) & 0x7FU;
            bool is_read = (val & 0x100U) != 0;
            uint32_t key = (2U << 8) | reg_addr;
            if (is_read) {
                s->spi_rx[2] = GPOINTER_TO_UINT(g_hash_table_lookup(s->spi_regs, GUINT_TO_POINTER(key)));
            } else {
                g_hash_table_insert(s->spi_regs, GUINT_TO_POINTER(key), GUINT_TO_POINTER(val & 0xFFU));
                s->spi_rx[2] = val & 0xFFU;
            }
            dm5_bus_spi_log(s, 2, val, s->spi_rx[2]);
        }
    }

    /* LCDC (0x40270000) start & interrupt control */
    if (addr == 0x40270010U) {
        s->lcd_enabled = (val & 1U) != 0;
    } else if (addr == 0x40270068U) {
        s->lcd_int_en |= val;
    } else if (addr == 0x4027006CU) {
        s->lcd_int_en &= ~val;
    } else if (addr == 0x40270070U) {
        s->lcd_int_sts &= ~val;
        if (val == 0) {
            s->lcd_int_sts = 0;
        }
        dm5_aint_set_irq(s, 20, s->lcd_int_sts != 0 ? 1 : 0);
    }

    /* Track exact IMC Layer 0/1/2/3 framebuffer base registers */
    if (addr == 0x40260334U || addr == 0x40260234U ||
        addr == 0x40260434U || addr == 0x40260534U) {
        if (val >= DM5_SDRAM_BASE && val < (DM5_SDRAM_BASE + DM5_SDRAM_SIZE - 0x20000)) {
            s->lcd_fb_addr = val;
            s->lcd_enabled = true;
        }
    }

    /* Capture direct PCM0 TX FIFO writes (0x400D0000..0x400D00FF) */
    if (addr == 0x400D0024U || addr == 0x400D0028U) {
        uint8_t sample[4];
        memcpy(sample, &val, 4);
        dm5_audio_push(s, sample, size <= 4 ? size : 4);
    }

    g_hash_table_insert(s->reg_store, GUINT_TO_POINTER(addr), GUINT_TO_POINTER(val));
}

/* -------------------- 0x60000000 SPXK701 DSP HLE -------------------- */

static uint64_t dm5_dsp_read(void *opaque, hwaddr offset, unsigned size)
{
    DM5State *s = opaque;
    uint32_t addr = 0x60000000U + (uint32_t)offset;
    uint32_t val = 0;

    if (addr >= 0x60000100U && addr < 0x60000200U) {
        /*
         * FUN_3019d6f4 writes 0xFFFFFFFF to 0x600001B4 (+0x34 from 0x60000180)
         * and 2 to 0x60000140 (-0x40 from 0x60000180), then polls for completion.
         * Returning 0 on status poll signals immediate DSP acknowledgement.
         */
        val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr)));
        if (addr == 0x600001B4U || addr == 0x60000140U) {
            val = 0;
        }
    } else if (offset + size <= 0x100000U && s->dsp_sram) {
        memcpy(&val, s->dsp_sram + offset, size <= 4 ? size : 4);
    }

    if (s->trace_mmio) {
        dm5_log_mmio(s, addr, val, size, false);
    }
    return val;
}

static void dm5_dsp_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    DM5State *s = opaque;
    uint32_t addr = 0x60000000U + (uint32_t)offset;
    uint32_t val = (uint32_t)value;

    if (s->trace_mmio) {
        dm5_log_mmio(s, addr, val, size, true);
    }

    if (addr >= 0x60000100U && addr < 0x60000200U) {
        s->dsp_cmd_count++;
        g_hash_table_insert(s->reg_store, GUINT_TO_POINTER(addr), GUINT_TO_POINTER(val));
    } else if (offset + size <= 0x100000U && s->dsp_sram) {
        memcpy(s->dsp_sram + offset, &val, size <= 4 ? size : 4);
    }
}

/* -------------------- Generic MMIO (AB0, USB) -------------------- */

static uint64_t dm5_generic_read(void *opaque, hwaddr offset, unsigned size, uint32_t base)
{
    DM5State *s = opaque;
    uint32_t addr = base + (uint32_t)offset;
    uint32_t val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr)));
    if (s->trace_mmio) {
        dm5_log_mmio(s, addr, val, size, false);
    }
    return val;
}

static void dm5_generic_write(void *opaque, hwaddr offset, uint64_t value, unsigned size, uint32_t base)
{
    DM5State *s = opaque;
    uint32_t addr = base + (uint32_t)offset;
    uint32_t val = (uint32_t)value;
    if (s->trace_mmio) {
        dm5_log_mmio(s, addr, val, size, true);
    }
    g_hash_table_insert(s->reg_store, GUINT_TO_POINTER(addr), GUINT_TO_POINTER(val));
}

static uint64_t dm5_ab0_cs2_read(void *o, hwaddr off, unsigned sz) { return dm5_generic_read(o, off, sz, 0x20000000U); }
static void dm5_ab0_cs2_write(void *o, hwaddr off, uint64_t v, unsigned sz) { dm5_generic_write(o, off, v, sz, 0x20000000U); }
static uint64_t dm5_ab0_cfg_read(void *o, hwaddr off, unsigned sz) { return dm5_generic_read(o, off, sz, 0x2FFF0000U); }
static void dm5_ab0_cfg_write(void *o, hwaddr off, uint64_t v, unsigned sz) { dm5_generic_write(o, off, v, sz, 0x2FFF0000U); }
/* -------------------- EM1-D512 USB 2.0 UDC (0xCC010000, nbu2ss) -------------------- */

#define EM1D_UDC_BASE       0xCC010000U
#define EM1D_UDC_IRQ        16

#define UDC_CTRL_BASE_EN    (1U << 0)
#define UDC_CTRL_SOFTRST    (1U << 1)
#define UDC_CTRL_CONNECTB   (1U << 2)

#define UDC_STA_VBUS        (1U << 0)
#define UDC_STA_SPEED_HS    (1U << 1)

#define UDC_INT_VBUS        (1U << 0)
#define UDC_INT_BUS_RESET   (1U << 1)
#define UDC_INT_SETUP_DATA  (1U << 4)
#define UDC_INT_EP0_IN      (1U << 5)
#define UDC_INT_EP0_OUT     (1U << 6)
#define UDC_INT_EPN_BIT(n)  (1U << (8U + (uint32_t)(n)))

#define UDC_EP0_SEND_ZLP    (1U << 6)
#define UDC_EP0_STA_SETUP   (1U << 0)
#define UDC_EP0_STA_IN_END  (1U << 1)

#define UDC_EPN_EN          (1U << 0)
#define UDC_EPN_DIR_IN      (1U << 1)
#define UDC_EPN_CLR_FIFO    (1U << 5)
#define UDC_EPN_SEND_ZLP    (1U << 6)
#define UDC_EPN_START_TX    (1U << 7)
#define UDC_EPN_STA_IN_END  (1U << 0)
#define UDC_EPN_STA_OUT_RDY (1U << 1)

enum {
    UDC_HOST_IDLE = 0,
    UDC_HOST_RESET,
    UDC_HOST_GET_DEV,
    UDC_HOST_SET_ADDR,
    UDC_HOST_GET_CFG9,
    UDC_HOST_GET_CFG_FULL,
    UDC_HOST_SET_CFG,
    UDC_HOST_SET_DTR,
    UDC_HOST_READY,
};

static void dm5_udc_update_irq(DM5State *s)
{
    bool pending = (s->udc_int_sta & s->udc_int_ena) != 0U;
    dm5_aint_set_irq(s, EM1D_UDC_IRQ, pending ? 1 : 0);
}

static void dm5_udc_raise(DM5State *s, uint32_t bits)
{
    s->udc_int_sta |= bits;
    dm5_udc_update_irq(s);
}

static void dm5_udc_schedule(DM5State *s, int64_t delay_ns)
{
    if (s->udc_timer) {
        timer_mod(s->udc_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + delay_ns);
    }
}

static void dm5_udc_send_setup(DM5State *s, const uint8_t pkt[8], uint32_t expect_in)
{
    s->udc_setup0 = (uint32_t)pkt[0] | ((uint32_t)pkt[1] << 8) |
                    ((uint32_t)pkt[2] << 16) | ((uint32_t)pkt[3] << 24);
    s->udc_setup1 = (uint32_t)pkt[4] | ((uint32_t)pkt[5] << 8) |
                    ((uint32_t)pkt[6] << 16) | ((uint32_t)pkt[7] << 24);
    s->udc_ep0_sta |= UDC_EP0_STA_SETUP;
    s->udc_ep0_collect_len = 0;
    s->udc_ep0_expect_len = expect_in;
    s->udc_waiting_rsp = true;
    dm5_udc_raise(s, UDC_INT_SETUP_DATA);
}

static void dm5_udc_pump_h2d(DM5State *s)
{
    const int ep = 2; /* CDC Bulk OUT = EP2 */
    if (!s->udc_configured) {
        return;
    }
    if (s->udc_epn_sta[ep] & UDC_EPN_STA_OUT_RDY) {
        return;
    }
    if (s->udc_h2d_head == s->udc_h2d_tail) {
        return;
    }
    uint32_t max_pkt = s->udc_epn_mps[ep] ? s->udc_epn_mps[ep] : 64U;
    if (max_pkt > sizeof(s->udc_epn_rx[ep])) {
        max_pkt = sizeof(s->udc_epn_rx[ep]);
    }
    uint32_t n = 0;
    while (n < max_pkt && s->udc_h2d_head != s->udc_h2d_tail) {
        s->udc_epn_rx[ep][n++] = s->udc_h2d_ring[s->udc_h2d_tail];
        s->udc_h2d_tail = (s->udc_h2d_tail + 1U) % sizeof(s->udc_h2d_ring);
    }
    s->udc_epn_rx_len[ep] = n;
    s->udc_epn_rx_pos[ep] = 0;
    s->udc_epn_len[ep] = n;
    s->udc_epn_sta[ep] |= UDC_EPN_STA_OUT_RDY;
    dm5_udc_raise(s, UDC_INT_EPN_BIT(ep));
}

static void dm5_udc_host_step(DM5State *s)
{
    bool pulled_up = ((s->udc_ctrl & UDC_CTRL_BASE_EN) != 0U) &&
                     ((s->udc_ctrl & UDC_CTRL_CONNECTB) == 0U);
    if (!s->udc_vbus || !pulled_up) {
        s->udc_host_state = UDC_HOST_IDLE;
        s->udc_configured = false;
        s->udc_waiting_rsp = false;
        return;
    }

    if (s->udc_waiting_rsp) {
        return;
    }

    switch (s->udc_host_state) {
    case UDC_HOST_IDLE:
        s->udc_host_state = UDC_HOST_RESET;
        s->udc_status = UDC_STA_VBUS | UDC_STA_SPEED_HS;
        s->udc_configured = false;
        s->udc_addr = 0;
        dm5_udc_raise(s, UDC_INT_BUS_RESET);
        dm5_udc_schedule(s, 5000000LL);
        break;
    case UDC_HOST_RESET: {
        static const uint8_t req[8] = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x12, 0x00 };
        s->udc_host_state = UDC_HOST_GET_DEV;
        dm5_udc_send_setup(s, req, 18);
        break;
    }
    case UDC_HOST_GET_DEV: {
        static const uint8_t req[8] = { 0x00, 0x05, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00 };
        s->udc_host_state = UDC_HOST_SET_ADDR;
        dm5_udc_send_setup(s, req, 0);
        break;
    }
    case UDC_HOST_SET_ADDR: {
        static const uint8_t req[8] = { 0x80, 0x06, 0x00, 0x02, 0x00, 0x00, 0x09, 0x00 };
        s->udc_host_state = UDC_HOST_GET_CFG9;
        dm5_udc_send_setup(s, req, 9);
        break;
    }
    case UDC_HOST_GET_CFG9: {
        uint16_t tot = s->udc_cfg_total ? s->udc_cfg_total : 67U;
        uint8_t req[8] = { 0x80, 0x06, 0x00, 0x02, 0x00, 0x00,
                           (uint8_t)(tot & 0xFF), (uint8_t)(tot >> 8) };
        s->udc_host_state = UDC_HOST_GET_CFG_FULL;
        dm5_udc_send_setup(s, req, tot);
        break;
    }
    case UDC_HOST_GET_CFG_FULL: {
        static const uint8_t req[8] = { 0x00, 0x09, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00 };
        s->udc_host_state = UDC_HOST_SET_CFG;
        dm5_udc_send_setup(s, req, 0);
        break;
    }
    case UDC_HOST_SET_CFG: {
        s->udc_configured = true;
        s->udc_enum_step_count++;
        if (s->udc_dtr || s->udc_dtr_dirty) {
            uint8_t val = s->udc_dtr ? 0x03 : 0x00;
            uint8_t req[8] = { 0x21, 0x22, val, 0x00, 0x00, 0x00, 0x00, 0x00 };
            s->udc_dtr_dirty = false;
            s->udc_host_state = UDC_HOST_SET_DTR;
            dm5_udc_send_setup(s, req, 0);
        } else {
            s->udc_host_state = UDC_HOST_READY;
            dm5_udc_pump_h2d(s);
        }
        break;
    }
    case UDC_HOST_SET_DTR:
        s->udc_host_state = UDC_HOST_READY;
        dm5_udc_pump_h2d(s);
        break;
    case UDC_HOST_READY:
        if (s->udc_dtr_dirty) {
            uint8_t val = s->udc_dtr ? 0x03 : 0x00;
            uint8_t req[8] = { 0x21, 0x22, val, 0x00, 0x00, 0x00, 0x00, 0x00 };
            s->udc_dtr_dirty = false;
            s->udc_host_state = UDC_HOST_SET_DTR;
            dm5_udc_send_setup(s, req, 0);
        } else {
            dm5_udc_pump_h2d(s);
        }
        break;
    }
}

static void dm5_udc_timer_cb(void *opaque)
{
    dm5_udc_host_step((DM5State *)opaque);
}

static void dm5_udc_ep0_tx_complete(DM5State *s)
{
    uint32_t pkt_len = s->udc_ep0_tx_len;
    if (s->udc_waiting_rsp) {
        for (uint32_t i = 0; i < pkt_len && s->udc_ep0_collect_len < sizeof(s->udc_ep0_collect); ++i) {
            s->udc_ep0_collect[s->udc_ep0_collect_len++] = s->udc_ep0_tx[i];
        }
    }
    s->udc_ep0_tx_len = 0;
    s->udc_ep0_len = 0;
    s->udc_ep0_sta |= UDC_EP0_STA_IN_END;
    dm5_udc_raise(s, UDC_INT_EP0_IN);

    if (s->udc_waiting_rsp) {
        bool done = (s->udc_ep0_expect_len == 0) ||
                    (s->udc_ep0_collect_len >= s->udc_ep0_expect_len) ||
                    (pkt_len < 64U);
        if (done) {
            if (s->udc_host_state == UDC_HOST_GET_DEV && s->udc_ep0_collect_len >= 12) {
                s->udc_desc_vid = (uint16_t)s->udc_ep0_collect[8] |
                                  ((uint16_t)s->udc_ep0_collect[9] << 8);
                s->udc_desc_pid = (uint16_t)s->udc_ep0_collect[10] |
                                  ((uint16_t)s->udc_ep0_collect[11] << 8);
            } else if (s->udc_host_state == UDC_HOST_GET_CFG9 && s->udc_ep0_collect_len >= 4) {
                s->udc_cfg_total = (uint16_t)s->udc_ep0_collect[2] |
                                   ((uint16_t)s->udc_ep0_collect[3] << 8);
            }
            s->udc_waiting_rsp = false;
            dm5_udc_schedule(s, 2000000LL);
        }
    }
}

static uint32_t dm5_udc_reg_read(DM5State *s, uint32_t roff)
{
    switch (roff) {
    case 0x0000: return s->udc_ctrl;
    case 0x0004: return s->udc_status;
    case 0x0008: return s->udc_addr;
    case 0x0018: return s->udc_setup0;
    case 0x001C: return s->udc_setup1;
    case 0x0020: return s->udc_int_sta;
    case 0x0024: return s->udc_int_ena;
    case 0x0028: return s->udc_ep0_ctrl;
    case 0x002C: return s->udc_ep0_sta;
    case 0x0030: return s->udc_ep0_iena;
    case 0x0034: return s->udc_ep0_len;
    case 0x0038: {
        uint32_t w = 0;
        for (int i = 0; i < 4 && s->udc_ep0_rx_pos < s->udc_ep0_rx_len; ++i) {
            w |= ((uint32_t)s->udc_ep0_rx[s->udc_ep0_rx_pos++] << (i * 8));
        }
        return w;
    }
    default: break;
    }
    if (roff >= 0x0040 && roff < 0x00A0) {
        uint32_t ep = ((roff - 0x0040) / 0x20) + 1U;
        uint32_t er = (roff - 0x0040) % 0x20;
        switch (er) {
        case 0x00: return s->udc_epn_ctrl[ep];
        case 0x04: return s->udc_epn_sta[ep];
        case 0x08: return s->udc_epn_iena[ep];
        case 0x10: return (s->udc_epn_mps[ep] << 16) | (s->udc_epn_len[ep] & 0xFFFFU);
        case 0x14: {
            uint32_t w = 0;
            for (int i = 0; i < 4 && s->udc_epn_rx_pos[ep] < s->udc_epn_rx_len[ep]; ++i) {
                w |= ((uint32_t)s->udc_epn_rx[ep][s->udc_epn_rx_pos[ep]++] << (i * 8));
            }
            if (s->udc_epn_rx_pos[ep] >= s->udc_epn_rx_len[ep] && s->udc_h2d_head != s->udc_h2d_tail) {
                dm5_udc_schedule(s, 500000LL);
            }
            return w;
        }
        default: break;
        }
    }
    return 0;
}

static void dm5_udc_reg_write(DM5State *s, uint32_t roff, uint32_t val)
{
    switch (roff) {
    case 0x0000: {
        uint32_t old = s->udc_ctrl;
        if (val & UDC_CTRL_SOFTRST) {
            s->udc_ctrl = val & ~UDC_CTRL_SOFTRST;
            s->udc_addr = 0;
            s->udc_int_sta = 0;
            s->udc_ep0_sta = 0;
            s->udc_ep0_tx_len = 0;
            s->udc_configured = false;
            s->udc_waiting_rsp = false;
            s->udc_host_state = UDC_HOST_IDLE;
            dm5_udc_update_irq(s);
        } else {
            s->udc_ctrl = val;
        }
        bool was_up = ((old & UDC_CTRL_BASE_EN) && !(old & UDC_CTRL_CONNECTB));
        bool now_up = ((s->udc_ctrl & UDC_CTRL_BASE_EN) && !(s->udc_ctrl & UDC_CTRL_CONNECTB));
        if (now_up && !was_up && s->udc_vbus) {
            s->udc_host_state = UDC_HOST_IDLE;
            s->udc_waiting_rsp = false;
            dm5_udc_schedule(s, 5000000LL);
        } else if (!now_up && was_up) {
            s->udc_host_state = UDC_HOST_IDLE;
            s->udc_configured = false;
            s->udc_waiting_rsp = false;
        }
        return;
    }
    case 0x0008: s->udc_addr = val & 0x7FU; return;
    case 0x0020: s->udc_int_sta &= ~val; dm5_udc_update_irq(s); return;
    case 0x0024: s->udc_int_ena = val; dm5_udc_update_irq(s); return;
    case 0x0028:
        s->udc_ep0_ctrl = val;
        if (val & UDC_EP0_SEND_ZLP) {
            s->udc_ep0_tx_len = 0;
            dm5_udc_ep0_tx_complete(s);
        }
        return;
    case 0x002C: s->udc_ep0_sta &= ~val; return;
    case 0x0030: s->udc_ep0_iena = val; return;
    case 0x0034:
        s->udc_ep0_len = val & 0xFFFFU;
        s->udc_ep0_tx_len = 0;
        return;
    case 0x003C: {
        for (int i = 0; i < 4 && s->udc_ep0_tx_len < s->udc_ep0_len &&
                        s->udc_ep0_tx_len < sizeof(s->udc_ep0_tx); ++i) {
            s->udc_ep0_tx[s->udc_ep0_tx_len++] = (uint8_t)((val >> (i * 8)) & 0xFFU);
        }
        if (s->udc_ep0_tx_len >= s->udc_ep0_len && s->udc_ep0_len > 0) {
            dm5_udc_ep0_tx_complete(s);
        }
        return;
    }
    default: break;
    }
    if (roff >= 0x0040 && roff < 0x00A0) {
        uint32_t ep = ((roff - 0x0040) / 0x20) + 1U;
        uint32_t er = (roff - 0x0040) % 0x20;
        switch (er) {
        case 0x00:
            s->udc_epn_ctrl[ep] = val & ~(UDC_EPN_CLR_FIFO | UDC_EPN_SEND_ZLP | UDC_EPN_START_TX);
            if (val & UDC_EPN_CLR_FIFO) {
                s->udc_epn_tx_len[ep] = 0;
                s->udc_epn_rx_len[ep] = 0;
                s->udc_epn_rx_pos[ep] = 0;
                s->udc_epn_sta[ep] = 0;
            }
            if (val & UDC_EPN_START_TX) {
                if (ep == 2 && s->udc_epn_tx_len[ep] > 0 &&
                    qemu_chr_fe_backend_connected(&s->usb_chr)) {
                    qemu_chr_fe_write_all(&s->usb_chr, s->udc_epn_tx[ep], s->udc_epn_tx_len[ep]);
                }
                s->udc_epn_tx_len[ep] = 0;
                s->udc_epn_len[ep] = 0;
                s->udc_epn_sta[ep] |= UDC_EPN_STA_IN_END;
                dm5_udc_raise(s, UDC_INT_EPN_BIT(ep));
            }
            return;
        case 0x04: s->udc_epn_sta[ep] &= ~val; return;
        case 0x08: s->udc_epn_iena[ep] = val; return;
        case 0x10:
            s->udc_epn_mps[ep] = (val >> 16) & 0xFFFFU;
            s->udc_epn_len[ep] = val & 0xFFFFU;
            s->udc_epn_tx_len[ep] = 0;
            return;
        case 0x18:
            for (int i = 0; i < 4 && s->udc_epn_tx_len[ep] < s->udc_epn_len[ep] &&
                            s->udc_epn_tx_len[ep] < sizeof(s->udc_epn_tx[ep]); ++i) {
                s->udc_epn_tx[ep][s->udc_epn_tx_len[ep]++] = (uint8_t)((val >> (i * 8)) & 0xFFU);
            }
            return;
        default: break;
        }
    }
}

static int dm5_usb_chr_can_receive(void *opaque)
{
    DM5State *s = opaque;
    uint32_t used = (s->udc_h2d_head - s->udc_h2d_tail) % sizeof(s->udc_h2d_ring);
    return (int)(sizeof(s->udc_h2d_ring) - 1U - used);
}

static void dm5_usb_chr_receive(void *opaque, const uint8_t *buf, int size)
{
    DM5State *s = opaque;
    for (int i = 0; i < size; ++i) {
        uint32_t next = (s->udc_h2d_head + 1U) % sizeof(s->udc_h2d_ring);
        if (next != s->udc_h2d_tail) {
            s->udc_h2d_ring[s->udc_h2d_head] = buf[i];
            s->udc_h2d_head = next;
        }
    }
    dm5_udc_pump_h2d(s);
}

static void dm5_usb_chr_event(void *opaque, QEMUChrEvent event)
{
    DM5State *s = opaque;
    if (event == CHR_EVENT_OPENED) {
        s->usb_chr_connected = true;
        if (s->udc_vbus && !s->udc_dtr) {
            s->udc_dtr = true;
            s->udc_dtr_dirty = true;
            dm5_udc_schedule(s, 2000000LL);
        }
    } else if (event == CHR_EVENT_CLOSED) {
        s->usb_chr_connected = false;
        if (s->udc_dtr) {
            s->udc_dtr = false;
            s->udc_dtr_dirty = true;
            dm5_udc_schedule(s, 2000000LL);
        }
    }
}

static uint64_t dm5_usb_read(void *o, hwaddr off, unsigned sz)
{
    DM5State *s = o;
    uint32_t addr = 0xCC000000U + (uint32_t)off;
    if (addr >= EM1D_UDC_BASE && addr < EM1D_UDC_BASE + 0x200U) {
        return dm5_udc_reg_read(s, addr - EM1D_UDC_BASE);
    }
    return dm5_generic_read(o, off, sz, 0xCC000000U);
}

static void dm5_usb_write(void *o, hwaddr off, uint64_t v, unsigned sz)
{
    DM5State *s = o;
    uint32_t addr = 0xCC000000U + (uint32_t)off;
    if (addr >= EM1D_UDC_BASE && addr < EM1D_UDC_BASE + 0x200U) {
        dm5_udc_reg_write(s, addr - EM1D_UDC_BASE, (uint32_t)v);
        return;
    }
    dm5_generic_write(o, off, v, sz, 0xCC000000U);
}

static uint64_t dm5_memc_read(void *opaque, hwaddr offset, unsigned size)
{
    DM5State *s = opaque;
    uint32_t addr = 0x80000000U + (uint32_t)offset;
    uint32_t val = 0;
    if (addr != 0x80010730U) {
        val = GPOINTER_TO_UINT(g_hash_table_lookup(s->reg_store, GUINT_TO_POINTER(addr)));
    }
    if (s->trace_mmio) {
        dm5_log_mmio(s, addr, val, size, false);
    }
    return val;
}

static void dm5_memc_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    DM5State *s = opaque;
    uint32_t addr = 0x80000000U + (uint32_t)offset;
    if (addr == 0x80010730U) {
        if (s->trace_mmio) {
            dm5_log_mmio(s, addr, (uint32_t)value, size, true);
        }
        return;
    }
    dm5_generic_write(opaque, offset, value, size, 0x80000000U);
}

static const MemoryRegionOps dm5_apb_ops = {
    .read = dm5_apb_read, .write = dm5_apb_write, .endianness = DEVICE_LITTLE_ENDIAN,
};
static const MemoryRegionOps dm5_periph50_ops = {
    .read = dm5_periph50_read, .write = dm5_periph50_write, .endianness = DEVICE_LITTLE_ENDIAN,
};
static const MemoryRegionOps dm5_hs_ops = {
    .read = dm5_hs_read, .write = dm5_hs_write, .endianness = DEVICE_LITTLE_ENDIAN,
};
static const MemoryRegionOps dm5_dsp_ops = {
    .read = dm5_dsp_read, .write = dm5_dsp_write, .endianness = DEVICE_LITTLE_ENDIAN,
};
static const MemoryRegionOps dm5_ab0_cs2_ops = {
    .read = dm5_ab0_cs2_read, .write = dm5_ab0_cs2_write, .endianness = DEVICE_LITTLE_ENDIAN,
};
static const MemoryRegionOps dm5_ab0_cfg_ops = {
    .read = dm5_ab0_cfg_read, .write = dm5_ab0_cfg_write, .endianness = DEVICE_LITTLE_ENDIAN,
};
static const MemoryRegionOps dm5_usb_ops = {
    .read = dm5_usb_read, .write = dm5_usb_write, .endianness = DEVICE_LITTLE_ENDIAN,
};
static const MemoryRegionOps dm5_memc_ops = {
    .read = dm5_memc_read, .write = dm5_memc_write, .endianness = DEVICE_LITTLE_ENDIAN,
};

/* -------------------- dm5-ctl JSON-lines Control Channel -------------------- */

static void dm5_ctl_send(DM5State *s, const char *json_line)
{
    if (!qemu_chr_fe_backend_connected(&s->ctl_chr)) {
        return;
    }
    qemu_chr_fe_write_all(&s->ctl_chr, (const uint8_t *)json_line, strlen(json_line));
    qemu_chr_fe_write_all(&s->ctl_chr, (const uint8_t *)"\n", 1);
}

static int dm5_key_name_to_bit(DM5State *s, const char *name)
{
    if (s->board == &olympus_ls100_board) {
        /* LS-100 5x4 matrix, bit = row*4+col, rows 86,108,109,85,111 x
         * cols 7,3,2,8 (table 0x301b4f94, scan FUN_3004e3b0, dispatch
         * FUN_30090baa). Verified in emulation via checker `key state`
         * (all 20 bits scan active-low; bits 17-19 have no event code).
         * Event codes: UP2 DOWN3 LEFT4 RIGHT5 OK6 at the same GIO pairs
         * and with the same codes as DM-5; REC code 0x0b likewise.
         * Remaining names are INFERRED from the guidance key-name order
         * (UP DOWN LEFT RIGHT OK F1 F2 F3 REC PLAY STOP ERASE HOME LIST
         * MENU S_UP S_DOWN) against dispatch codes 7,8,9,0x0d..0x14;
         * physical naming still needs Robbie's hardware press test.
         * "F1" is kept at bit 12 (row85/col7) because that is the
         * dual-boot stub trigger position (bootkey=F1); the event-code
         * evidence instead puts a candidate F1 (code 7) at bit 9, named
         * FN1 here, and MENU (code 0x11) at bit 12. Do not rename the
         * trigger until the hardware press test settles it. */
        static const struct { const char *name; int bit; } ls100_map[] = {
            { "F3", 0 }, { "S_UP", 1 }, { "VOL_UP", 1 },
            { "F2", 2 }, { "ERASE", 3 },
            { "UP", 4 }, { "DOWN", 5 }, { "RIGHT", 6 }, { "HOME", 7 },
            { "LEFT", 8 }, { "FN1", 9 }, { "OK", 10 }, { "PLAY", 15 },
            { "STOP", 11 }, { "MENU", 12 }, { "F1", 12 },
            { "LIST", 13 }, { "REC", 14 },
            { "S_DOWN", 16 }, { "VOL_DOWN", 16 },
        };
        if (g_ascii_strncasecmp(name, "BIT", 3) == 0 && name[3] >= '0' && name[3] <= '9') {
            int b = atoi(name + 3);
            return (b >= 0 && b < 20) ? b : -1;
        }
        for (int i = 0; i < (int)ARRAY_SIZE(ls100_map); i++) {
            if (g_ascii_strcasecmp(name, ls100_map[i].name) == 0) {
                return ls100_map[i].bit;
            }
        }
        return -1;
    }
    /* Raw matrix bit override for diagnostics (BIT0..BIT11) */
    if (g_ascii_strncasecmp(name, "BIT", 3) == 0 && name[3] >= '0' && name[3] <= '9') {
        int b = atoi(name + 3);
        return (b >= 0 && b < 12) ? b : -1;
    }
    /* Verified Olympus DM-5 4x3 GPIO keypad matrix mapping (from FUN_3002ed1c,
     * FUN_301a9ea2, FUN_30207ecc, FUN_3004f8ee):
     *   bit 0 (GIO 86/7): unused
     *   bit 1 (GIO 86/3): side VOICE button (ev 0x0D on DM-5)
     *   bit 2 (GIO 86/2): F3 right soft key (ev 9)
     *   bit 3 (GIO 108/7): UP (ev 2)
     *   bit 4 (GIO 108/3): DOWN (ev 3)
     *   bit 5 (GIO 108/2): RIGHT (ev 5)
     *   bit 6 (GIO 109/7): LEFT (ev 4)
     *   bit 7 (GIO 109/3): STOP (ev 10)
     *   bit 8 (GIO 109/2): OK / SELECT / PLAY (ev 6)
     *   bit 9 (GIO 85/7): F1 left soft key (ev 7)
     *   bit 10 (GIO 85/3): F2 middle soft key (ev 8)
     *   bit 11 (GIO 85/2): REC (ev 11)
     */
    static const struct { const char *name; int bit; } map[] = {
        { "UP",       3 }, { "VOL_UP",   3 },
        { "DOWN",     4 }, { "VOL_DOWN", 4 },
        { "RIGHT",    5 },
        { "LEFT",     6 },
        { "OK",       8 }, { "PLAY",     8 }, { "SELECT", 8 },
        { "STOP",     7 },
        { "REC",     11 },
        { "F1",       9 }, { "MENU",     9 },
        { "F2",      10 }, { "LIST",    10 },
        { "F3",       2 }, { "ERASE",    2 },
        { "VOICE",    1 },
    };
    for (int i = 0; i < (int)ARRAY_SIZE(map); i++) {
        if (g_ascii_strcasecmp(name, map[i].name) == 0) {
            return map[i].bit;
        }
    }
    return -1;
}

static void dm5_ctl_handle_line(DM5State *s, const char *line)
{
    g_autofree char *reply = NULL;

    if (strstr(line, "\"cmd\":\"ping\"") || strstr(line, "\"cmd\": \"ping\"")) {
        reply = g_strdup("{\"ok\":true,\"pong\":true}");
    } else if (strstr(line, "\"cmd\":\"status\"") || strstr(line, "\"cmd\": \"status\"")) {
        CPUARMState *env = &s->cpu->env;
        reply = g_strdup_printf(
            "{\"ok\":true,\"pc\":\"0x%08x\",\"sp\":\"0x%08x\",\"lr\":\"0x%08x\","
            "\"cpsr\":\"0x%08x\",\"sctlr\":\"0x%08x\",\"ttbr0\":\"0x%08x\","
            "\"mmu\":%s,\"thumb\":%s,\"ticks\":%llu,\"vsync\":%llu,"
            "\"mmio_events\":%llu,\"key_mask\":%u,\"hold\":%s,\"power\":%s,"
            "\"headphone\":%s,\"extmic\":%s,"
            "\"leds\":%u,\"backlight\":%u,\"lcd_fb\":\"0x%08x\",\"lcd_enabled\":%s,"
            "\"audio_bytes\":%llu,\"dsp_cmds\":%u,"
            "\"usb_vbus\":%s,\"usb_configured\":%s,\"usb_dtr\":%s,\"usb_addr\":%u,"
            "\"usb_vid\":\"0x%04x\",\"usb_pid\":\"0x%04x\","
            "\"aint_ien\":[\"0x%08x\",\"0x%08x\",\"0x%08x\"],"
            "\"aint_raw\":[\"0x%08x\",\"0x%08x\",\"0x%08x\"]}",
            env->regs[15], env->regs[13], env->regs[14],
            cpsr_read(env), (uint32_t)env->cp15.sctlr_s,
            (uint32_t)env->cp15.ttbr0_s,
            (env->cp15.sctlr_s & 1) ? "true" : "false",
            env->thumb ? "true" : "false",
            (unsigned long long)s->tick_count,
            (unsigned long long)s->vsync_count,
            (unsigned long long)s->mmio_seq,
            s->key_mask,
            s->hold_switch ? "true" : "false",
            s->power_switch ? "true" : "false",
            s->headphone_inserted ? "true" : "false",
            s->extmic_inserted ? "true" : "false",
            s->led_state, s->backlight_pwm,
            s->lcd_fb_addr, s->lcd_enabled ? "true" : "false",
            (unsigned long long)s->audio_bytes_written,
            s->dsp_cmd_count,
            s->udc_vbus ? "true" : "false",
            s->udc_configured ? "true" : "false",
            s->udc_dtr ? "true" : "false",
            s->udc_addr,
            s->udc_desc_vid, s->udc_desc_pid,
            s->aint_ien[0], s->aint_ien[1], s->aint_ien[2],
            s->aint_raw[0], s->aint_raw[1], s->aint_raw[2]);
    } else if (strstr(line, "\"cmd\":\"regs\"") || strstr(line, "\"cmd\": \"regs\"")) {
        CPUARMState *env = &s->cpu->env;
        reply = g_strdup_printf(
            "{\"ok\":true,\"r\":[%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u],"
            "\"cpsr\":%u,\"sctlr\":%u,\"ttbr0\":%u,\"dacr\":%u,\"contextidr\":%u}",
            env->regs[0], env->regs[1], env->regs[2], env->regs[3],
            env->regs[4], env->regs[5], env->regs[6], env->regs[7],
            env->regs[8], env->regs[9], env->regs[10], env->regs[11],
            env->regs[12], env->regs[13], env->regs[14], env->regs[15],
            cpsr_read(env), (uint32_t)env->cp15.sctlr_s,
            (uint32_t)env->cp15.ttbr0_s, (uint32_t)env->cp15.dacr_s,
            (uint32_t)env->cp15.contextidr_s);
    } else if (strstr(line, "\"cmd\":\"key\"")) {
        const char *kp = strstr(line, "\"key\":\"");
        const char *dp = strstr(line, "\"down\":");
        if (kp && dp) {
            char kname[32] = {0};
            kp += 7;
            size_t n = 0;
            while (kp[n] && kp[n] != '"' && n < sizeof(kname) - 1) {
                kname[n] = kp[n];
                n++;
            }
            bool down = (strncmp(dp + 7, "true", 4) == 0);
            int bit = dm5_key_name_to_bit(s, kname);
            if (bit >= 0) {
                uint32_t mask = 1U << bit;
                int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
                if (down) {
                    s->key_mask |= mask;
                    s->key_release_pending &= ~mask;
                    s->key_down_ns[bit] = now;
                    dm5_key_schedule_release(s);
                } else {
                    if (!(s->key_mask & mask) || (now - s->key_down_ns[bit] >= DM5_KEY_MIN_HOLD_NS)) {
                        s->key_mask &= ~mask;
                        s->key_release_pending &= ~mask;
                        dm5_key_schedule_release(s);
                    } else {
                        /* Latch short tap until firmware completes 2x50ms debounce scans */
                        s->key_release_pending |= mask;
                        dm5_key_schedule_release(s);
                    }
                }
                reply = g_strdup_printf("{\"ok\":true,\"key\":\"%s\",\"down\":%s,\"key_mask\":%u}",
                                        kname, down ? "true" : "false", s->key_mask);
            } else {
                reply = g_strdup_printf("{\"ok\":false,\"error\":\"unknown key: %s\"}", kname);
            }
        } else {
            reply = g_strdup("{\"ok\":false,\"error\":\"invalid key payload\"}");
        }
    } else if (strstr(line, "\"cmd\":\"usb\"")) {
        const char *vp = strstr(line, "\"vbus\":");
        if (vp) {
            bool nv = (strncmp(vp + 7, "true", 4) == 0);
            if (nv != s->udc_vbus) {
                s->udc_vbus = nv;
                if (nv) {
                    s->udc_status |= UDC_STA_VBUS;
                    s->udc_host_state = UDC_HOST_IDLE;
                    s->udc_waiting_rsp = false;
                    dm5_udc_raise(s, UDC_INT_VBUS);
                    dm5_udc_schedule(s, 5000000LL);
                } else {
                    s->udc_status &= ~(UDC_STA_VBUS | UDC_STA_SPEED_HS);
                    s->udc_configured = false;
                    s->udc_waiting_rsp = false;
                    s->udc_host_state = UDC_HOST_IDLE;
                    dm5_udc_raise(s, UDC_INT_VBUS);
                }
            }
        }
        const char *dp = strstr(line, "\"dtr\":");
        if (dp) {
            bool nd = (strncmp(dp + 6, "true", 4) == 0);
            if (nd != s->udc_dtr) {
                s->udc_dtr = nd;
                s->udc_dtr_dirty = true;
                dm5_udc_schedule(s, 2000000LL);
            }
        }
        reply = g_strdup_printf(
            "{\"ok\":true,\"usb_vbus\":%s,\"usb_configured\":%s,\"usb_dtr\":%s,"
            "\"usb_addr\":%u,\"usb_vid\":\"0x%04x\",\"usb_pid\":\"0x%04x\"}",
            s->udc_vbus ? "true" : "false",
            s->udc_configured ? "true" : "false",
            s->udc_dtr ? "true" : "false",
            s->udc_addr, s->udc_desc_vid, s->udc_desc_pid);
    } else if (strstr(line, "\"cmd\":\"sd_eject\"")) {
        s->sdhi[0].present = false;
        s->sdhi[0].info1 |= 0x0008U; /* SD_INFO1 CARD_REM */
        g_hash_table_insert(s->spi_regs, GUINT_TO_POINTER((0U << 8) | 4U), GUINT_TO_POINTER(0x01U));
        dm5_sdhi_update_irq(s, 0);
        reply = g_strdup("{\"ok\":true,\"sd_present\":false}");
    } else if (strstr(line, "\"cmd\":\"sd_insert\"")) {
        s->sdhi[0].present = (s->sd_blk != NULL);
        if (s->sdhi[0].present) {
            s->sdhi[0].info1 |= 0x0010U; /* SD_INFO1 CARD_INS */
        }
        g_hash_table_insert(s->spi_regs, GUINT_TO_POINTER((0U << 8) | 4U),
                            GUINT_TO_POINTER(s->sdhi[0].present ? 0x00U : 0x01U));
        dm5_sdhi_update_irq(s, 0);
        reply = g_strdup_printf("{\"ok\":true,\"sd_present\":%s}", s->sdhi[0].present ? "true" : "false");
    } else if (strstr(line, "\"cmd\":\"switch\"")) {
        bool hold = strstr(line, "\"name\":\"hold\"") != NULL;
        bool headphone = strstr(line, "\"name\":\"headphone\"") != NULL;
        bool extmic = strstr(line, "\"name\":\"extmic\"") != NULL;

        if (s->board->gio4_headphone ? hold : (headphone || extmic)) {
            reply = g_strdup("{\"ok\":false,\"error\":\"unsupported switch on this board\"}");
        } else if (hold) {
            s->hold_switch = strstr(line, "\"value\":true") != NULL;
            reply = g_strdup_printf("{\"ok\":true,\"hold\":%s}", s->hold_switch ? "true" : "false");
        } else if (headphone) {
            s->headphone_inserted = strstr(line, "\"value\":true") != NULL;
            reply = g_strdup_printf("{\"ok\":true,\"headphone\":%s}", s->headphone_inserted ? "true" : "false");
        } else if (extmic) {
            s->extmic_inserted = strstr(line, "\"value\":true") != NULL;
            reply = g_strdup_printf("{\"ok\":true,\"extmic\":%s}", s->extmic_inserted ? "true" : "false");
        } else if (strstr(line, "\"name\":\"power\"")) {
            s->power_switch = strstr(line, "\"value\":true") != NULL;
            reply = g_strdup_printf("{\"ok\":true,\"power\":%s}", s->power_switch ? "true" : "false");
        } else {
            reply = g_strdup("{\"ok\":false,\"error\":\"unknown switch\"}");
        }
    } else if (strstr(line, "\"cmd\":\"screen\"")) {
        size_t npix = (size_t)s->lcd_width * s->lcd_height;
        g_autofree uint16_t *fb16 = g_malloc0(npix * 2);
        if (s->lcd_fb_addr >= DM5_SDRAM_BASE &&
            s->lcd_fb_addr + npix * 2 <= DM5_SDRAM_BASE + DM5_SDRAM_SIZE) {
            address_space_read(&address_space_memory, s->lcd_fb_addr,
                               MEMTXATTRS_UNSPECIFIED, fb16, npix * 2);
        }
        /* Fast 64-bit FNV-1a dirty hash over framebuffer words + display state */
        uint64_t h = 14695981039346656037ULL;
        h = (h ^ (uint64_t)s->lcd_fb_addr) * 1099511628211ULL;
        h = (h ^ ((uint64_t)s->lcd_enabled << 8 | (uint64_t)s->backlight_pwm)) * 1099511628211ULL;
        const uint64_t *w64 = (const uint64_t *)fb16;
        size_t nw64 = (npix * 2) / 8;
        for (size_t i = 0; i < nw64; i++) {
            h ^= w64[i];
            h *= 1099511628211ULL;
        }
        char hash_str[17];
        snprintf(hash_str, sizeof(hash_str), "%016llx", (unsigned long long)h);

        bool unchanged = false;
        const char *sp = strstr(line, "\"since\":\"");
        if (sp) {
            sp += 9;
            if (strncmp(sp, hash_str, 16) == 0 && sp[16] == '"') {
                unchanged = true;
            }
        }

        if (unchanged) {
            reply = g_strdup_printf(
                "{\"ok\":true,\"unchanged\":true,\"hash\":\"%s\",\"width\":%u,\"height\":%u,"
                "\"fb_addr\":\"0x%08x\",\"enabled\":%s,\"backlight\":%u}",
                hash_str, s->lcd_width, s->lcd_height, s->lcd_fb_addr,
                s->lcd_enabled ? "true" : "false", s->backlight_pwm);
        } else {
            g_autofree uint8_t *rgba = g_malloc(npix * 4);
            for (size_t i = 0; i < npix; i++) {
                uint16_t p = le16_to_cpu(fb16[i]);
                uint8_t r5 = (p >> 11) & 0x1F;
                uint8_t g6 = (p >> 5) & 0x3F;
                uint8_t b5 = p & 0x1F;
                rgba[i * 4 + 0] = (uint8_t)((r5 << 3) | (r5 >> 2));
                rgba[i * 4 + 1] = (uint8_t)((g6 << 2) | (g6 >> 4));
                rgba[i * 4 + 2] = (uint8_t)((b5 << 3) | (b5 >> 2));
                rgba[i * 4 + 3] = 255;
            }
            g_autofree char *b64 = g_base64_encode(rgba, npix * 4);
            reply = g_strdup_printf(
                "{\"ok\":true,\"unchanged\":false,\"hash\":\"%s\",\"width\":%u,\"height\":%u,"
                "\"fb_addr\":\"0x%08x\",\"enabled\":%s,\"backlight\":%u,\"rgba_b64\":\"%s\"}",
                hash_str, s->lcd_width, s->lcd_height, s->lcd_fb_addr,
                s->lcd_enabled ? "true" : "false", s->backlight_pwm, b64);
        }
    } else if (strstr(line, "\"cmd\":\"audio_drain\"")) {
        uint32_t frame_align = (s->audio_channels ? s->audio_channels : 2U) * 2U;
        uint32_t avail = s->audio_count & ~(frame_align - 1U);
        if (avail > 65536U) {
            avail = 65536U;
        }
        g_autofree uint8_t *buf = g_malloc(avail > 0 ? avail : 1);
        uint32_t first = DM5_AUDIO_RING_SZ - s->audio_rpos;
        if (first > avail) {
            first = avail;
        }
        if (first > 0) {
            memcpy(buf, s->audio_ring + s->audio_rpos, first);
        }
        if (avail > first) {
            memcpy(buf + first, s->audio_ring, avail - first);
        }
        s->audio_rpos = (s->audio_rpos + avail) % DM5_AUDIO_RING_SZ;
        s->audio_count -= avail;
        g_autofree char *b64 = g_base64_encode(buf, avail);
        reply = g_strdup_printf(
            "{\"ok\":true,\"sample_rate\":%u,\"channels\":%u,\"bytes\":%u,"
            "\"total_bytes\":%llu,\"pcm_b64\":\"%s\"}",
            s->audio_sample_rate, s->audio_channels, avail,
            (unsigned long long)s->audio_bytes_written, b64);
    } else if (strstr(line, "\"cmd\":\"mmio_unique\"")) {
        GString *gs = g_string_new("{\"ok\":true,\"events\":[");
        for (uint32_t i = 0; i < s->mmio_first_count; i++) {
            DM5MmioEvent *ev = &s->mmio_first[i];
            if (i > 0) g_string_append_c(gs, ',');
            g_string_append_printf(gs,
                "{\"seq\":%llu,\"pc\":\"0x%08x\",\"addr\":\"0x%08x\","
                "\"val\":\"0x%08x\",\"rw\":\"%s\",\"size\":%u}",
                (unsigned long long)ev->seq, ev->pc, ev->addr, ev->val,
                ev->is_write ? "W" : "R", ev->size);
        }
        g_string_append(gs, "]}");
        reply = g_string_free(gs, FALSE);
    } else if (strstr(line, "\"cmd\":\"mmio_log\"")) {
        GString *gs = g_string_new("{\"ok\":true,\"events\":[");
        uint64_t count = s->mmio_seq < 64 ? s->mmio_seq : 64;
        uint64_t start = s->mmio_seq - count;
        for (uint64_t i = 0; i < count; i++) {
            DM5MmioEvent *ev = &s->mmio_log[(start + i) % DM5_MMIO_LOG_CAP];
            if (i > 0) g_string_append_c(gs, ',');
            g_string_append_printf(gs,
                "{\"seq\":%llu,\"pc\":\"0x%08x\",\"addr\":\"0x%08x\","
                "\"val\":\"0x%08x\",\"rw\":\"%s\",\"size\":%u}",
                (unsigned long long)ev->seq, ev->pc, ev->addr, ev->val,
                ev->is_write ? "W" : "R", ev->size);
        }
        g_string_append(gs, "]}");
        reply = g_string_free(gs, FALSE);
    } else if (strstr(line, "\"cmd\":\"trace\"")) {
        s->trace_mmio = strstr(line, "\"enabled\":false") == NULL;
        s->trace_mmio_stderr = strstr(line, "\"stderr\":true") != NULL;
        reply = g_strdup_printf("{\"ok\":true,\"trace_mmio\":%s,\"stderr\":%s}",
                                s->trace_mmio ? "true" : "false",
                                s->trace_mmio_stderr ? "true" : "false");
    } else if (strstr(line, "\"cmd\":\"irq\"")) {
        const char *np = strstr(line, "\"num\":");
        int irq = np ? atoi(np + 6) : -1;
        bool lvl = strstr(line, "\"level\":0") == NULL;
        if (irq >= 0 && irq < 96) {
            dm5_aint_set_irq(s, irq, lvl ? 1 : 0);
            reply = g_strdup_printf("{\"ok\":true,\"irq\":%d,\"level\":%d}", irq, lvl ? 1 : 0);
        } else {
            reply = g_strdup("{\"ok\":false,\"error\":\"invalid irq\"}");
        }
    } else {
        reply = g_strdup("{\"ok\":false,\"error\":\"unknown command\"}");
    }

    dm5_ctl_send(s, reply);
}

static int dm5_ctl_can_receive(void *opaque)
{
    return 1024;
}

static void dm5_ctl_receive(void *opaque, const uint8_t *buf, int size)
{
    DM5State *s = opaque;
    for (int i = 0; i < size; i++) {
        char c = (char)buf[i];
        if (c == '\n' || c == '\r') {
            if (s->ctl_line_len > 0) {
                s->ctl_line[s->ctl_line_len] = '\0';
                dm5_ctl_handle_line(s, s->ctl_line);
                s->ctl_line_len = 0;
            }
        } else if (s->ctl_line_len < sizeof(s->ctl_line) - 1) {
            s->ctl_line[s->ctl_line_len++] = c;
        }
    }
}

/* -------------------- Reset & Machine Init -------------------- */

static void dm5_reset(void *opaque)
{
    DM5State *s = opaque;
    CPUState *cs = CPU(s->cpu);
    cpu_reset(cs);

    s->cpu->env.regs[15] = s->entry_pc;
    s->cpu->env.regs[13] = 0xA001FFF0U;
    /* ARM SVC mode (0x13) with IRQ/FIQ disabled */
    cpsr_write(&s->cpu->env, 0xD3, CPSR_M | CPSR_I | CPSR_F, CPSRWriteRaw);
    /* Match boot_reset_cp15 (0xa000008c): DACR = 5 (Domain 0/1 = Client) */
    s->cpu->env.cp15.dacr_s = 5;
    s->cpu->env.cp15.dacr_ns = 5;

    memset(s->aint_ien, 0, sizeof(s->aint_ien));
    memset(s->aint_raw, 0, sizeof(s->aint_raw));
    memset(s->gio_dir, 0, sizeof(s->gio_dir));
    s->gio_out[0] = 0xFFFFFFFFU;
    s->gio_out[1] = 0xFFFFFFFFU;
    s->gio_out[2] = 0xFFFFFFFFU;
    s->gio_out[3] = 0xFFFFFFFFU;
    s->gio_in[0] = 0xFFFFFFFFU;
    s->gio_in[1] = 0xFFFFFFFFU;
    s->gio_in[2] = 0xFFFFFFFFU;
    s->gio_in[3] = 0xFFFFFFFFU;
    /* CHG pinmux/pull reset state (Stage-1 boot_configure_bus_controller & OS FUN_3012e81a/a8 program these) */
    for (int i = 0; i < 8; i++) {
        s->chg_pinsel[i] = 0x55555555U;
    }
    for (int i = 0; i < 16; i++) {
        s->chg_pull[i] = 0x11111111U;
    }
    /* Match EM1-D512 Boot ROM handoff on SDHI1 after reading 4 KB stub (LBA 1..8) */
    if (s->boot_sram && s->sdhi[1].present) {
        s->sdhi[1].is_hc = true;
        s->sdhi[1].arg0 = 8;
        s->sdhi[1].arg1 = 0;
        s->sdhi[1].blk_size = 512;
        s->sdhi[1].info1 = 0;
        s->sdhi[1].info2 = 0;
        s->sdhi[1].xfer_active = false;
    }
    /* Match boot_init_clock_pll (0xa00001e4) SMU PLL registers for SDRAM fast-boot */
    s->smu_0080 = 0x00000101U;
    s->smu_0220 = 0;
    s->smu_0264 = 0;
    g_hash_table_insert(s->reg_store, GUINT_TO_POINTER(0xC0110080U), GUINT_TO_POINTER(0x00000101U));
    g_hash_table_insert(s->reg_store, GUINT_TO_POINTER(0xC0110084U), GUINT_TO_POINTER(0x00000079U));
    g_hash_table_insert(s->reg_store, GUINT_TO_POINTER(0xC011008CU), GUINT_TO_POINTER(0x00000059U));
    g_hash_table_insert(s->reg_store, GUINT_TO_POINTER(0xC0110094U), GUINT_TO_POINTER(0x00000037U));
    /* sbprc (SPI0) reg 4 bit 0 = microSD Card Detect (active-low: 1 = no card inserted) */
    g_hash_table_insert(s->spi_regs, GUINT_TO_POINTER((0U << 8) | 4U),
                        GUINT_TO_POINTER(s->sdhi[0].present ? 0x00U : 0x01U));
    if (s->board == &olympus_ls100_board) {
        /* ADAU1761 power-on defaults + R2023 RTC seeded from host time */
        for (size_t i = 0; i < ARRAY_SIZE(adau1761_defaults); i++) {
            g_hash_table_insert(
                s->i2c_regs,
                GUINT_TO_POINTER(dm5_i2c_key(0, 0x38,
                                             adau1761_defaults[i].reg)),
                GUINT_TO_POINTER((uint32_t)adau1761_defaults[i].val));
        }
        s->rtc_base_host = (int64_t)time(NULL);
        s->rtc_base_virt_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        memset(s->rtc_regs, 0, sizeof(s->rtc_regs));
        memset(s->rtc_stage, 0, sizeof(s->rtc_stage));
        s->rtc_stage_mask = 0;
    }
    s->key_mask = s->boot_key_mask;
    s->key_release_pending = 0;
    memset(s->key_down_ns, 0, sizeof(s->key_down_ns));
    if (s->key_release_timer) {
        timer_del(s->key_release_timer);
    }
    s->power_switch = true;
    s->backlight_pwm = 255;
    s->led_state = 0x4;
    s->audio_rpos = 0;
    s->audio_wpos = 0;
    s->audio_count = 0;
    s->pcm_tx_q_count = 0;
    s->pcm_rx_q_count = 0;
    s->pcm_tx_base_ns = 0;
    s->pcm_tx_last_done_ns = 0;
    s->pcm_tx_frames = 0;
    s->pcm_rx_base_ns = 0;
    s->pcm_rx_last_done_ns = 0;
    s->pcm_rx_frames = 0;
    memset(s->dsp_rx_busy, 0, sizeof(s->dsp_rx_busy));
    s->dsp_msg_q_head = s->dsp_msg_q_tail = s->dsp_msg_q_count = 0;
    dm5_dsp_src_reset(s);
    s->dvm_in_head = s->dvm_in_tail = s->dvm_in_count = 0;
    s->dvm_out_head = s->dvm_out_tail = s->dvm_out_count = 0;
}

static void olympus_init(MachineState *machine, const OlympusBoard *board)
{
    DM5State *s = g_new0(DM5State, 1);
    s->board = board;
    MemoryRegion *sysmem = get_system_memory();

    s->reg_store = g_hash_table_new(g_direct_hash, g_direct_equal);
    s->mmio_seen = g_hash_table_new(g_direct_hash, g_direct_equal);
    s->i2c_regs = g_hash_table_new(g_direct_hash, g_direct_equal);
    s->spi_regs = g_hash_table_new(g_direct_hash, g_direct_equal);
    s->dsp_sram = g_malloc0(0x100000U);
    s->lcd_width = board->lcd_width;
    s->lcd_height = board->lcd_height;
    s->lcd_bpp = 16;
    s->lcd_fb_addr = 0x33800000U;
    s->audio_sample_rate = 44100;
    s->audio_channels = 2;
    s->audio_rpos = 0;
    s->audio_wpos = 0;
    s->audio_count = 0;
    s->pcm_tx_q_count = 0;
    s->pcm_rx_q_count = 0;
    s->src_in_sr = 16000;
    s->src_out_sr = 44100;
    s->src_in_ch = 1;
    s->src_out_ch = 2;
    s->trace_mmio = true;

    /* CPU: ARM1176JZF-S */
    Object *cpuobj = object_new(ARM_CPU_TYPE_NAME("arm1176"));
    s->cpu = ARM_CPU(cpuobj);
    qdev_realize(DEVICE(s->cpu), NULL, &error_fatal);
    s->cpu_irq = qdev_get_gpio_in(DEVICE(s->cpu), ARM_CPU_IRQ);
    s->cpu_fiq = qdev_get_gpio_in(DEVICE(s->cpu), ARM_CPU_FIQ);

    /* RAM & SRAM Regions matching DM-5 L1 page table */
    memory_region_init_ram(&s->flash, NULL, "dm5.flash", DM5_FLASH_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, DM5_FLASH_BASE, &s->flash);

    memory_region_init_ram(&s->sdram, NULL, "dm5.sdram", DM5_SDRAM_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, DM5_SDRAM_BASE, &s->sdram);

    memory_region_init_ram(&s->sram, NULL, "dm5.sram", DM5_SRAM_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, DM5_SRAM_BASE, &s->sram);

    memory_region_init_io(&s->mmio_memc, NULL, &dm5_memc_ops, s, "em1d.memc", 0x100000);
    memory_region_add_subregion(sysmem, DM5_EXT80_BASE, &s->mmio_memc);

    memory_region_init_ram(&s->ext80, NULL, "dm5.ext80", DM5_EXT80_SIZE - 0x100000, &error_fatal);
    memory_region_add_subregion(sysmem, DM5_EXT80_BASE + 0x100000, &s->ext80);

    /* EM1-D512 MMIO Regions */
    memory_region_init_io(&s->mmio_ab0_cs2, NULL, &dm5_ab0_cs2_ops, s, "em1d.ab0_cs2", 0x100000);
    memory_region_add_subregion(sysmem, 0x20000000U, &s->mmio_ab0_cs2);

    memory_region_init_io(&s->mmio_ab0_cfg, NULL, &dm5_ab0_cfg_ops, s, "em1d.ab0_cfg", 0x10000);
    memory_region_add_subregion(sysmem, 0x2FFF0000U, &s->mmio_ab0_cfg);

    memory_region_init_io(&s->mmio_hs, NULL, &dm5_hs_ops, s, "em1d.hs", 0x300000);
    memory_region_add_subregion(sysmem, 0x40000000U, &s->mmio_hs);

    memory_region_init_io(&s->mmio_periph50, NULL, &dm5_periph50_ops, s, "em1d.periph50", 0x100000);
    memory_region_add_subregion(sysmem, 0x50000000U, &s->mmio_periph50);

    memory_region_init_io(&s->mmio_dsp, NULL, &dm5_dsp_ops, s, "em1d.dsp", 0x100000);
    memory_region_add_subregion(sysmem, 0x60000000U, &s->mmio_dsp);

    memory_region_init_io(&s->mmio_apb, NULL, &dm5_apb_ops, s, "em1d.apb", 0x200000);
    memory_region_add_subregion(sysmem, 0xC0000000U, &s->mmio_apb);

    memory_region_init_io(&s->mmio_usb, NULL, &dm5_usb_ops, s, "em1d.usb", 0x100000);
    memory_region_add_subregion(sysmem, 0xCC000000U, &s->mmio_usb);

    /* Attach optional microSD (sd) and eMMC (emmc) block backends */
    s->sd_blk = blk_by_name("sd");
    s->emmc_blk = blk_by_name("emmc");
    memset(s->sdhi, 0, sizeof(s->sdhi));
    s->sdhi[0].present = (s->sd_blk != NULL);
    s->sdhi[0].info1_mask = 0xFFFFU;
    s->sdhi[0].info2_mask = 0xFFFFU;
    if (s->sd_blk) {
        blk_set_perm(s->sd_blk, BLK_PERM_CONSISTENT_READ | BLK_PERM_WRITE,
                     BLK_PERM_ALL, &error_fatal);
        int64_t sdlen = blk_getlength(s->sd_blk);
        s->sd_total_sectors = (sdlen > 0) ? (uint32_t)(sdlen / 512) : (32U * 2048U);
    }
    s->sdhi[1].present = (s->emmc_blk != NULL);
    s->sdhi[1].info1_mask = 0xFFFFU;
    s->sdhi[1].info2_mask = 0xFFFFU;
    if (s->emmc_blk) {
        blk_set_perm(s->emmc_blk, BLK_PERM_CONSISTENT_READ | BLK_PERM_WRITE,
                     BLK_PERM_ALL, &error_fatal);
        int64_t blen = blk_getlength(s->emmc_blk);
        s->emmc_total_sectors = (blen > 0) ? (uint32_t)(blen / 512) : (192U * 2048U);
    }

    /* Load unmodified DM-5 firmware binary (-kernel res251.bin) */
    s->entry_pc = DM5_SDRAM_BASE + board->entry_offset;
    if (machine->kernel_filename) {
        gsize len = 0;
        gchar *buf = NULL;
        GError *gerr = NULL;
        if (!g_file_get_contents(machine->kernel_filename, &buf, &len, &gerr)) {
            error_report("olympus-dm5: failed to read firmware '%s': %s",
                         machine->kernel_filename, gerr->message);
            exit(1);
        }
        s->fw_buf = (uint8_t *)buf;
        s->fw_size = (size_t)len;

        /* Optional command-line flags via -append */
        if (machine->kernel_cmdline) {
            if (strstr(machine->kernel_cmdline, "boot=sram")) {
                s->entry_pc = DM5_SRAM_BASE;
                s->boot_sram = true;
            }
            if (strstr(machine->kernel_cmdline, "trace=stderr")) {
                s->trace_mmio_stderr = true;
            }
            if (strstr(machine->kernel_cmdline, "trace=bus")) {
                s->trace_bus = true;
            }
            const char *bk = strstr(machine->kernel_cmdline, "bootkey=");
            if (bk) {
                bk += 8;
                char tok[32];
                while (*bk && *bk != ' ') {
                    size_t n = 0;
                    while (*bk && *bk != ',' && *bk != ' ' && n < sizeof(tok) - 1) {
                        tok[n++] = *bk++;
                    }
                    tok[n] = '\0';
                    int bit = dm5_key_name_to_bit(s, tok);
                    if (bit >= 0) {
                        s->boot_key_mask |= (1U << bit);
                    }
                    if (*bk == ',') {
                        bk++;
                    }
                }
            }
        }

        /* First 4 KB (0x0000..0x0FFF) -> SRAM 0xA0000000 */
        size_t sram_len = len < 0x1000 ? len : 0x1000;
        address_space_write(&address_space_memory, DM5_SRAM_BASE,
                            MEMTXATTRS_UNSPECIFIED, s->fw_buf, sram_len);

        /* Remainder (0x1000..) -> SDRAM 0x30000000 ONLY in sdram fast-boot mode.
         * In boot=sram mode, leave SDRAM zeroed so Stage-1 genuinely loads from eMMC! */
        if (!s->boot_sram && len > 0x1000) {
            size_t sdram_len = len - 0x1000;
            if (sdram_len > DM5_SDRAM_SIZE) {
                sdram_len = DM5_SDRAM_SIZE;
            }
            address_space_write(&address_space_memory, DM5_SDRAM_BASE,
                                MEMTXATTRS_UNSPECIFIED, s->fw_buf + 0x1000, sdram_len);
        }
    }

    /* Wire serial0 -> UART0 (DM-5 built-in shell) */
    if (serial_hd(0)) {
        qemu_chr_fe_init(&s->uart0_chr, serial_hd(0), &error_abort);
        qemu_chr_fe_set_handlers(&s->uart0_chr, dm5_uart0_can_receive,
                                 dm5_uart0_receive, NULL, NULL, s, NULL, true);
    }

    /* Wire serial1 -> dm5-ctl JSON control channel */
    if (serial_hd(1)) {
        qemu_chr_fe_init(&s->ctl_chr, serial_hd(1), &error_abort);
        qemu_chr_fe_set_handlers(&s->ctl_chr, dm5_ctl_can_receive,
                                 dm5_ctl_receive, NULL, NULL, s, NULL, true);
    }

    /* Wire serial2 -> virtual USB CDC-ACM host bulk bridge */
    if (serial_hd(2)) {
        qemu_chr_fe_init(&s->usb_chr, serial_hd(2), &error_abort);
        qemu_chr_fe_set_handlers(&s->usb_chr, dm5_usb_chr_can_receive,
                                 dm5_usb_chr_receive, dm5_usb_chr_event,
                                 NULL, s, NULL, true);
    }

    /* Timers */
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->udc_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dm5_udc_timer_cb, s);
    s->tick_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dm5_tick_cb, s);
    s->tick_next_ns = now + 1000000LL;
    timer_mod(s->tick_timer, s->tick_next_ns);

    s->vsync_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dm5_vsync_cb, s);
    s->vsync_next_ns = now + 16666667LL;
    timer_mod(s->vsync_timer, s->vsync_next_ns);

    s->key_release_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dm5_key_release_cb, s);
    s->dsp_boot_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dm5_dsp_boot_cb, s);
    s->pcm_tx_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dm5_pcm_tx_dma_cb, s);
    s->pcm_rx_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dm5_pcm_rx_dma_cb, s);

    qemu_register_reset(dm5_reset, s);
}

static void olympus_dm5_init(MachineState *machine)
{
    olympus_init(machine, &olympus_dm5_board);
}
static void olympus_ls100_init(MachineState *machine)
{
    olympus_init(machine, &olympus_ls100_board);
}
static void olympus_dm5_machine_init(MachineClass *mc)
{
    mc->desc = "Olympus DM-5 Voice Recorder (EMMA Mobile 1-D512 / ARM1176JZF-S)";
    mc->init = olympus_dm5_init;
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("arm1176");
    mc->default_ram_size = DM5_SDRAM_SIZE;
    mc->max_cpus = 1;
}
static void olympus_ls100_machine_init(MachineClass *mc)
{
    mc->desc = "Olympus LS-100 Linear PCM Recorder (EMMA Mobile 1-D512 / ARM1176JZF-S)";
    mc->init = olympus_ls100_init;
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("arm1176");
    mc->default_ram_size = DM5_SDRAM_SIZE;
    mc->max_cpus = 1;
}

DEFINE_MACHINE("olympus-dm5", olympus_dm5_machine_init)
DEFINE_MACHINE("olympus-ls100", olympus_ls100_machine_init)
