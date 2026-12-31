#include "udc_nbu2ss.h"

void udc_hw_init(void) {
    /* Soft-reset controller while keeping D+ pull-up disconnected. */
    udc_write(UDC_USB_CONTROL, UDC_CTRL_SOFTRST | UDC_CTRL_CONNECTB);
    udc_write(UDC_USB_CONTROL, UDC_CTRL_BASE_EN | UDC_CTRL_PHY_EN | UDC_CTRL_HS_EN | UDC_CTRL_CONNECTB);
    udc_write(UDC_USB_ADDRESS, 0U);
    udc_write(UDC_USB_INT_STA, 0xFFFFFFFFU);
    udc_write(UDC_USB_INT_ENA,
              UDC_INT_VBUS | UDC_INT_BUS_RESET | UDC_INT_SUSPEND | UDC_INT_RESUME |
              UDC_INT_SETUP_DATA | UDC_INT_EP0_IN | UDC_INT_EP0_OUT);
    udc_write(UDC_EP0_CONTROL, UDC_EP0_CLR_RX | UDC_EP0_CLR_TX);
    udc_write(UDC_EP0_STATUS, 0xFFFFFFFFU);
    udc_write(UDC_EP0_INT_ENA, 0x7U);
}

void udc_hw_connect(bool enable) {
    uint32_t ctrl = udc_read(UDC_USB_CONTROL);
    ctrl |= UDC_CTRL_BASE_EN | UDC_CTRL_PHY_EN | UDC_CTRL_HS_EN;
    if (enable) {
        ctrl &= ~UDC_CTRL_CONNECTB; /* pull D+ high */
    } else {
        ctrl |= UDC_CTRL_CONNECTB;  /* release D+ */
    }
    udc_write(UDC_USB_CONTROL, ctrl);
}

bool udc_hw_vbus_present(void) {
    return (udc_read(UDC_USB_STATUS) & UDC_STA_VBUS) != 0U;
}

bool udc_hw_is_high_speed(void) {
    return (udc_read(UDC_USB_STATUS) & UDC_STA_SPEED_HS) != 0U;
}

void udc_hw_set_address(uint8_t addr) {
    udc_write(UDC_USB_ADDRESS, (uint32_t)(addr & 0x7FU));
}

void udc_hw_ep0_write_fifo(const uint8_t *data, uint16_t len) {
    udc_write(UDC_EP0_LENGTH, (uint32_t)len);
    uint16_t i = 0;
    while (i + 4U <= len) {
        uint32_t w = (uint32_t)data[i]
                   | ((uint32_t)data[i + 1U] << 8)
                   | ((uint32_t)data[i + 2U] << 16)
                   | ((uint32_t)data[i + 3U] << 24);
        udc_write(UDC_EP0_WRITE, w);
        i = (uint16_t)(i + 4U);
    }
    if (i < len) {
        uint32_t w = 0;
        for (uint16_t k = 0; i + k < len; ++k) {
            w |= ((uint32_t)data[i + k] << (k * 8U));
        }
        udc_write(UDC_EP0_WRITE, w);
    }
    if (len == 0U) {
        udc_write(UDC_EP0_CONTROL, UDC_EP0_SEND_ZLP);
    }
}

uint16_t udc_hw_ep0_read_fifo(uint8_t *data, uint16_t max_len) {
    uint16_t avail = (uint16_t)(udc_read(UDC_EP0_LENGTH) & 0xFFFFU);
    uint16_t to_read = (avail < max_len) ? avail : max_len;
    uint16_t i = 0;
    while (i + 4U <= to_read) {
        uint32_t w = udc_read(UDC_EP0_READ);
        data[i]      = (uint8_t)(w & 0xFFU);
        data[i + 1U] = (uint8_t)((w >> 8) & 0xFFU);
        data[i + 2U] = (uint8_t)((w >> 16) & 0xFFU);
        data[i + 3U] = (uint8_t)((w >> 24) & 0xFFU);
        i = (uint16_t)(i + 4U);
    }
    if (i < to_read) {
        uint32_t w = udc_read(UDC_EP0_READ);
        for (uint16_t k = 0; i + k < to_read; ++k) {
            data[i + k] = (uint8_t)((w >> (k * 8U)) & 0xFFU);
        }
    }
    return to_read;
}

void udc_hw_epn_write_fifo(uint8_t epnum, const uint8_t *data, uint16_t len) {
    if (epnum < 1U || epnum > 3U) return;
    uint32_t mps = udc_read(UDC_EPN_LEN_MPS(epnum)) & 0xFFFF0000U;
    udc_write(UDC_EPN_LEN_MPS(epnum), mps | (uint32_t)len);
    uint16_t i = 0;
    while (i + 4U <= len) {
        uint32_t w = (uint32_t)data[i]
                   | ((uint32_t)data[i + 1U] << 8)
                   | ((uint32_t)data[i + 2U] << 16)
                   | ((uint32_t)data[i + 3U] << 24);
        udc_write(UDC_EPN_WRITE(epnum), w);
        i = (uint16_t)(i + 4U);
    }
    if (i < len) {
        uint32_t w = 0;
        for (uint16_t k = 0; i + k < len; ++k) {
            w |= ((uint32_t)data[i + k] << (k * 8U));
        }
        udc_write(UDC_EPN_WRITE(epnum), w);
    }
    uint32_t ctrl = udc_read(UDC_EPN_CONTROL(epnum));
    if (len == 0U) {
        udc_write(UDC_EPN_CONTROL(epnum), ctrl | UDC_EPN_SEND_ZLP | UDC_EPN_START_TX);
    } else {
        udc_write(UDC_EPN_CONTROL(epnum), ctrl | UDC_EPN_START_TX);
    }
}

uint16_t udc_hw_epn_read_fifo(uint8_t epnum, uint8_t *data, uint16_t max_len) {
    if (epnum < 1U || epnum > 3U) return 0U;
    uint16_t avail = (uint16_t)(udc_read(UDC_EPN_LEN_MPS(epnum)) & 0xFFFFU);
    uint16_t to_read = (avail < max_len) ? avail : max_len;
    uint16_t i = 0;
    while (i + 4U <= to_read) {
        uint32_t w = udc_read(UDC_EPN_READ(epnum));
        data[i]      = (uint8_t)(w & 0xFFU);
        data[i + 1U] = (uint8_t)((w >> 8) & 0xFFU);
        data[i + 2U] = (uint8_t)((w >> 16) & 0xFFU);
        data[i + 3U] = (uint8_t)((w >> 24) & 0xFFU);
        i = (uint16_t)(i + 4U);
    }
    if (i < to_read) {
        uint32_t w = udc_read(UDC_EPN_READ(epnum));
        for (uint16_t k = 0; i + k < to_read; ++k) {
            data[i + k] = (uint8_t)((w >> (k * 8U)) & 0xFFU);
        }
    }
    return to_read;
}
