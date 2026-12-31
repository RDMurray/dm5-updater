#include "tusb_option.h"

#if CFG_TUD_ENABLED

#include "device/dcd.h"
#include "aint.h"
#include "udc_nbu2ss.h"

/* TinyUSB DCD driver for NEC/Renesas EMMA Mobile 1-D512 nbu2ss USB 2.0 UDC.
 * Supports EP0 control + EP1..EP3 bulk/interrupt endpoints in PIO FIFO mode.
 */

#define EM1D_MAX_EP 4U /* EP0..EP3 */

typedef struct {
    uint8_t  *buf;
    uint16_t  total;
    uint16_t  xferred;
    uint16_t  mps;
    bool      active;
    bool      is_in;
} em1d_ep_state_t;

static em1d_ep_state_t g_ep_in[EM1D_MAX_EP];
static em1d_ep_state_t g_ep_out[EM1D_MAX_EP];
static uint8_t         g_rhport = 0;

static void ep_reset_all_nonctrl(void) {
    for (uint8_t i = 1U; i < EM1D_MAX_EP; ++i) {
        g_ep_in[i].active = false;
        g_ep_in[i].buf = NULL;
        g_ep_in[i].total = 0;
        g_ep_in[i].xferred = 0;
        g_ep_out[i].active = false;
        g_ep_out[i].buf = NULL;
        g_ep_out[i].total = 0;
        g_ep_out[i].xferred = 0;
    }
}

static void ep0_start_in_chunk(void) {
    em1d_ep_state_t *ep = &g_ep_in[0];
    if (!ep->active) return;
    uint16_t rem = (uint16_t)(ep->total - ep->xferred);
    uint16_t chunk = (rem > ep->mps) ? ep->mps : rem;
    uint16_t off = ep->xferred;
    /* Advance BEFORE writing FIFO so synchronous IRQs see updated progress. */
    ep->xferred = (uint16_t)(off + chunk);
    udc_hw_ep0_write_fifo(ep->buf ? (ep->buf + off) : NULL, chunk);
}

static void epn_start_in_chunk(uint8_t epnum) {
    em1d_ep_state_t *ep = &g_ep_in[epnum];
    if (!ep->active) return;
    uint16_t rem = (uint16_t)(ep->total - ep->xferred);
    uint16_t chunk = (rem > ep->mps) ? ep->mps : rem;
    uint16_t off = ep->xferred;
    /* Advance BEFORE writing FIFO so synchronous IRQs see updated progress. */
    ep->xferred = (uint16_t)(off + chunk);
    udc_hw_epn_write_fifo(epnum, ep->buf ? (ep->buf + off) : NULL, chunk);
}

void dcd_int_handler(uint8_t rhport) {
    uint32_t sta = udc_read(UDC_USB_INT_STA);
    if (sta == 0U) return;

    /* Acknowledge asserted bits immediately */
    udc_write(UDC_USB_INT_STA, sta);

    if (sta & UDC_INT_VBUS) {
        if (!udc_hw_vbus_present()) {
            ep_reset_all_nonctrl();
            dcd_event_bus_signal(rhport, DCD_EVENT_UNPLUGGED, true);
        }
    }

    if (sta & UDC_INT_BUS_RESET) {
        ep_reset_all_nonctrl();
        g_ep_in[0].active = false;
        g_ep_out[0].active = false;
        g_ep_in[0].mps = 64U;
        g_ep_out[0].mps = 64U;
        udc_hw_set_address(0U);
        tusb_speed_t spd = udc_hw_is_high_speed() ? TUSB_SPEED_HIGH : TUSB_SPEED_FULL;
        dcd_event_bus_reset(rhport, spd, true);
    }

    if (sta & UDC_INT_SUSPEND) {
        dcd_event_bus_signal(rhport, DCD_EVENT_SUSPEND, true);
    }

    if (sta & UDC_INT_RESUME) {
        dcd_event_bus_signal(rhport, DCD_EVENT_RESUME, true);
    }

    if (sta & UDC_INT_SETUP_DATA) {
        uint8_t setup[8];
        uint32_t s0 = udc_read(UDC_SETUP_DATA0);
        uint32_t s1 = udc_read(UDC_SETUP_DATA1);
        setup[0] = (uint8_t)(s0 & 0xFFU);
        setup[1] = (uint8_t)((s0 >> 8) & 0xFFU);
        setup[2] = (uint8_t)((s0 >> 16) & 0xFFU);
        setup[3] = (uint8_t)((s0 >> 24) & 0xFFU);
        setup[4] = (uint8_t)(s1 & 0xFFU);
        setup[5] = (uint8_t)((s1 >> 8) & 0xFFU);
        setup[6] = (uint8_t)((s1 >> 16) & 0xFFU);
        setup[7] = (uint8_t)((s1 >> 24) & 0xFFU);
        udc_write(UDC_EP0_STATUS, UDC_EP0_STA_SETUP);
        g_ep_in[0].active = false;
        g_ep_out[0].active = false;
        dcd_event_setup_received(rhport, setup, true);
    }

    if (sta & UDC_INT_EP0_IN) {
        udc_write(UDC_EP0_STATUS, UDC_EP0_STA_IN_END);
        em1d_ep_state_t *ep = &g_ep_in[0];
        if (ep->active) {
            if (ep->xferred < ep->total) {
                ep0_start_in_chunk();
            } else {
                uint16_t done = ep->xferred;
                ep->active = false;
                dcd_event_xfer_complete(rhport, 0x80U, done, XFER_RESULT_SUCCESS, true);
            }
        }
    }

    if (sta & UDC_INT_EP0_OUT) {
        udc_write(UDC_EP0_STATUS, UDC_EP0_STA_OUT_END);
        em1d_ep_state_t *ep = &g_ep_out[0];
        if (ep->active) {
            uint16_t rem = (uint16_t)(ep->total - ep->xferred);
            uint16_t got = udc_hw_ep0_read_fifo(ep->buf ? (ep->buf + ep->xferred) : NULL, rem);
            ep->xferred = (uint16_t)(ep->xferred + got);
            if (ep->xferred >= ep->total || got < ep->mps) {
                uint16_t done = ep->xferred;
                ep->active = false;
                dcd_event_xfer_complete(rhport, 0x00U, done, XFER_RESULT_SUCCESS, true);
            }
        }
    }

    for (uint8_t epnum = 1U; epnum < EM1D_MAX_EP; ++epnum) {
        if ((sta & UDC_INT_EPN_MASK(epnum)) == 0U) continue;
        uint32_t epsta = udc_read(UDC_EPN_STATUS(epnum));
        udc_write(UDC_EPN_STATUS(epnum), epsta);

        if ((epsta & UDC_EPN_STA_IN_END) && g_ep_in[epnum].active) {
            em1d_ep_state_t *ep = &g_ep_in[epnum];
            if (ep->xferred < ep->total) {
                epn_start_in_chunk(epnum);
            } else {
                uint16_t done = ep->xferred;
                ep->active = false;
                dcd_event_xfer_complete(rhport, (uint8_t)(0x80U | epnum), done, XFER_RESULT_SUCCESS, true);
            }
        }

        if ((epsta & UDC_EPN_STA_OUT_RDY) && g_ep_out[epnum].active) {
            em1d_ep_state_t *ep = &g_ep_out[epnum];
            uint16_t rem = (uint16_t)(ep->total - ep->xferred);
            uint16_t got = udc_hw_epn_read_fifo(epnum, ep->buf ? (ep->buf + ep->xferred) : NULL, rem);
            ep->xferred = (uint16_t)(ep->xferred + got);
            if (ep->xferred >= ep->total || got < ep->mps) {
                uint16_t done = ep->xferred;
                ep->active = false;
                dcd_event_xfer_complete(rhport, epnum, done, XFER_RESULT_SUCCESS, true);
            }
        }
    }
}

static void udc_aint_isr(uint32_t irq, void *ctx) {
    (void)irq;
    (void)ctx;
    dcd_int_handler(g_rhport);
}

bool dcd_init(uint8_t rhport, const tusb_rhport_init_t *rh_init) {
    (void)rh_init;
    g_rhport = rhport;
    memset(g_ep_in, 0, sizeof(g_ep_in));
    memset(g_ep_out, 0, sizeof(g_ep_out));
    g_ep_in[0].mps = 64U;
    g_ep_out[0].mps = 64U;

    udc_hw_init();
    aint_register(EM1D_IRQ_USB_UDC, udc_aint_isr, NULL);
    udc_hw_connect(true);
    return true;
}

bool dcd_deinit(uint8_t rhport) {
    (void)rhport;
    dcd_int_disable(rhport);
    udc_hw_connect(false);
    return true;
}

void dcd_int_enable(uint8_t rhport) {
    (void)rhport;
    aint_enable(EM1D_IRQ_USB_UDC);
}

void dcd_int_disable(uint8_t rhport) {
    (void)rhport;
    aint_disable(EM1D_IRQ_USB_UDC);
}

void dcd_set_address(uint8_t rhport, uint8_t dev_addr) {
    udc_hw_set_address(dev_addr);
    /* Status stage ZLP IN */
    udc_hw_ep0_write_fifo(NULL, 0U);
    (void)rhport;
}

void dcd_remote_wakeup(uint8_t rhport) {
    (void)rhport;
}

void dcd_connect(uint8_t rhport) {
    (void)rhport;
    udc_hw_connect(true);
}

void dcd_disconnect(uint8_t rhport) {
    (void)rhport;
    udc_hw_connect(false);
}

void dcd_sof_enable(uint8_t rhport, bool en) {
    (void)rhport;
    (void)en;
}

bool dcd_edpt_open(uint8_t rhport, tusb_desc_endpoint_t const *desc_ep) {
    (void)rhport;
    uint8_t epnum = tu_edpt_number(desc_ep->bEndpointAddress);
    tusb_dir_t dir = tu_edpt_dir(desc_ep->bEndpointAddress);
    uint16_t mps = tu_edpt_packet_size(desc_ep);
    if (epnum == 0U || epnum >= EM1D_MAX_EP) return false;

    em1d_ep_state_t *ep = (dir == TUSB_DIR_IN) ? &g_ep_in[epnum] : &g_ep_out[epnum];
    ep->active = false;
    ep->buf = NULL;
    ep->total = 0;
    ep->xferred = 0;
    ep->mps = mps ? mps : 64U;
    ep->is_in = (dir == TUSB_DIR_IN);

    uint32_t ctrl = UDC_EPN_EN | UDC_EPN_CLR_FIFO;
    if (dir == TUSB_DIR_IN) ctrl |= UDC_EPN_DIR_IN;
    if (desc_ep->bmAttributes.xfer == TUSB_XFER_INTERRUPT) ctrl |= UDC_EPN_TYPE_INTR;
    else if (desc_ep->bmAttributes.xfer == TUSB_XFER_ISOCHRONOUS) ctrl |= UDC_EPN_TYPE_ISO;
    else ctrl |= UDC_EPN_TYPE_BULK;

    udc_write(UDC_EPN_LEN_MPS(epnum), ((uint32_t)ep->mps << 16));
    udc_write(UDC_EPN_CONTROL(epnum), ctrl);
    udc_write(UDC_EPN_INT_ENA(epnum), UDC_EPN_STA_IN_END | UDC_EPN_STA_OUT_RDY);
    udc_write(UDC_EPN_STATUS(epnum), 0xFFFFFFFFU);
    udc_write(UDC_USB_INT_ENA, udc_read(UDC_USB_INT_ENA) | UDC_INT_EPN_MASK(epnum));
    return true;
}

void dcd_edpt_close_all(uint8_t rhport) {
    (void)rhport;
    ep_reset_all_nonctrl();
    for (uint8_t epnum = 1U; epnum < EM1D_MAX_EP; ++epnum) {
        udc_write(UDC_EPN_CONTROL(epnum), 0U);
        udc_write(UDC_EPN_INT_ENA(epnum), 0U);
    }
}

bool dcd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t *buffer, uint16_t total_bytes, bool is_isr) {
    (void)is_isr;
    uint8_t epnum = tu_edpt_number(ep_addr);
    tusb_dir_t dir = tu_edpt_dir(ep_addr);
    if (epnum >= EM1D_MAX_EP) return false;

    em1d_ep_state_t *ep = (dir == TUSB_DIR_IN) ? &g_ep_in[epnum] : &g_ep_out[epnum];
    ep->buf = buffer;
    ep->total = total_bytes;
    ep->xferred = 0;
    ep->active = true;
    ep->is_in = (dir == TUSB_DIR_IN);

    if (epnum == 0U) {
        if (dir == TUSB_DIR_IN) {
            ep0_start_in_chunk();
        } else if (total_bytes == 0U) {
            /* Status OUT ZLP: completes immediately when host sends status stage */
        }
    } else {
        if (dir == TUSB_DIR_IN) {
            epn_start_in_chunk(epnum);
        } else {
            /* If an OUT packet is already pending in the FIFO, drain it now */
            if (udc_read(UDC_EPN_STATUS(epnum)) & UDC_EPN_STA_OUT_RDY) {
                udc_write(UDC_EPN_STATUS(epnum), UDC_EPN_STA_OUT_RDY);
                uint16_t got = udc_hw_epn_read_fifo(epnum, ep->buf, ep->total);
                ep->xferred = got;
                if (got >= ep->total || got < ep->mps) {
                    ep->active = false;
                    dcd_event_xfer_complete(rhport, ep_addr, got, XFER_RESULT_SUCCESS, is_isr);
                }
            }
        }
    }
    return true;
}

void dcd_edpt_stall(uint8_t rhport, uint8_t ep_addr) {
    (void)rhport;
    uint8_t epnum = tu_edpt_number(ep_addr);
    if (epnum == 0U) {
        udc_write(UDC_EP0_CONTROL, udc_read(UDC_EP0_CONTROL) | UDC_EP0_STALL);
    } else if (epnum < EM1D_MAX_EP) {
        udc_write(UDC_EPN_CONTROL(epnum), udc_read(UDC_EPN_CONTROL(epnum)) | UDC_EPN_STALL);
    }
}

void dcd_edpt_clear_stall(uint8_t rhport, uint8_t ep_addr) {
    (void)rhport;
    uint8_t epnum = tu_edpt_number(ep_addr);
    if (epnum > 0U && epnum < EM1D_MAX_EP) {
        udc_write(UDC_EPN_CONTROL(epnum), udc_read(UDC_EPN_CONTROL(epnum)) & ~UDC_EPN_STALL);
    }
}

bool dcd_edpt_iso_alloc(uint8_t rhport, uint8_t ep_addr, uint16_t largest_packet_size) {
    (void)rhport; (void)ep_addr; (void)largest_packet_size;
    return false;
}

bool dcd_edpt_iso_activate(uint8_t rhport, tusb_desc_endpoint_t const *desc_ep) {
    (void)rhport; (void)desc_ep;
    return false;
}

#endif /* CFG_TUD_ENABLED */
