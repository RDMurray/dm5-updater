#ifndef EM1D_UDC_NBU2SS_H
#define EM1D_UDC_NBU2SS_H

#include <stdbool.h>
#include <stdint.h>
#include "mmio.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Renesas/NEC EMMA Mobile 1-D512 USB 2.0 Function Controller (nbu2ss / emxx_udc)
 * register offsets (32-bit stride, relative to EM1D_USB_UDC_BASE).
 * Shared 1:1 with QEMU em1d_udc model in emulator/qemu/hw/arm/olympus_dm5.c.
 */
#define UDC_USB_CONTROL      0x0000U
#define UDC_USB_STATUS       0x0004U
#define UDC_USB_ADDRESS      0x0008U
#define UDC_USB_TEST         0x0010U
#define UDC_SETUP_DATA0      0x0018U
#define UDC_SETUP_DATA1      0x001CU
#define UDC_USB_INT_STA      0x0020U
#define UDC_USB_INT_ENA      0x0024U
#define UDC_EP0_CONTROL      0x0028U
#define UDC_EP0_STATUS       0x002CU
#define UDC_EP0_INT_ENA      0x0030U
#define UDC_EP0_LENGTH       0x0034U
#define UDC_EP0_READ         0x0038U
#define UDC_EP0_WRITE        0x003CU

/* EP1..EP3 bulk/interrupt/iso register blocks (stride 0x20 per endpoint) */
#define UDC_EPN_BASE(n)      (0x0040U + ((uint32_t)((n) - 1U) * 0x0020U))
#define UDC_EPN_CONTROL(n)   (UDC_EPN_BASE(n) + 0x00U)
#define UDC_EPN_STATUS(n)    (UDC_EPN_BASE(n) + 0x04U)
#define UDC_EPN_INT_ENA(n)   (UDC_EPN_BASE(n) + 0x08U)
#define UDC_EPN_BUF_MODE(n)  (UDC_EPN_BASE(n) + 0x0CU)
#define UDC_EPN_LEN_MPS(n)   (UDC_EPN_BASE(n) + 0x10U)
#define UDC_EPN_READ(n)      (UDC_EPN_BASE(n) + 0x14U)
#define UDC_EPN_WRITE(n)     (UDC_EPN_BASE(n) + 0x18U)

/* Virtual/PHY control bits */
#define UDC_CTRL_BASE_EN     (1U << 0)   /* Controller enable */
#define UDC_CTRL_SOFTRST     (1U << 1)   /* Soft reset (self-clearing) */
#define UDC_CTRL_CONNECTB    (1U << 2)   /* 0 = assert D+ pull-up (connect), 1 = disconnect */
#define UDC_CTRL_RSUM_IN     (1U << 3)
#define UDC_CTRL_HS_EN       (1U << 4)   /* Allow High-Speed negotiation */
#define UDC_CTRL_PHY_EN      (1U << 5)   /* Enable USB PHY clock */

/* USB_STATUS bits */
#define UDC_STA_VBUS         (1U << 0)   /* VBUS present */
#define UDC_STA_SPEED_HS     (1U << 1)   /* 1 = High-Speed, 0 = Full-Speed */
#define UDC_STA_CONFIG       (1U << 2)
#define UDC_STA_SUSPEND      (1U << 3)

/* USB_INT_STA / USB_INT_ENA bits */
#define UDC_INT_VBUS         (1U << 0)
#define UDC_INT_BUS_RESET    (1U << 1)
#define UDC_INT_SUSPEND      (1U << 2)
#define UDC_INT_RESUME       (1U << 3)
#define UDC_INT_SETUP_DATA   (1U << 4)
#define UDC_INT_EP0_IN       (1U << 5)
#define UDC_INT_EP0_OUT      (1U << 6)
#define UDC_INT_EPN_MASK(n)  (1U << (8U + (uint32_t)(n))) /* EP1=bit9, EP2=bit10, EP3=bit11 */

/* EP0_CONTROL bits */
#define UDC_EP0_ONAK         (1U << 0)
#define UDC_EP0_INAK         (1U << 1)
#define UDC_EP0_STALL        (1U << 2)
#define UDC_EP0_INAK_EN      (1U << 3)
#define UDC_EP0_CLR_RX       (1U << 4)
#define UDC_EP0_CLR_TX       (1U << 5)
#define UDC_EP0_SEND_ZLP     (1U << 6)

/* EP0_STATUS bits */
#define UDC_EP0_STA_SETUP    (1U << 0)
#define UDC_EP0_STA_IN_END   (1U << 1)
#define UDC_EP0_STA_OUT_END  (1U << 2)
#define UDC_EP0_STA_STALL    (1U << 3)

/* EPn_CONTROL bits */
#define UDC_EPN_EN           (1U << 0)
#define UDC_EPN_DIR_IN       (1U << 1)   /* 1 = IN (device->host), 0 = OUT (host->device) */
#define UDC_EPN_TYPE_BULK    (0U << 2)
#define UDC_EPN_TYPE_INTR    (1U << 2)
#define UDC_EPN_TYPE_ISO     (2U << 2)
#define UDC_EPN_STALL        (1U << 4)
#define UDC_EPN_CLR_FIFO     (1U << 5)
#define UDC_EPN_SEND_ZLP     (1U << 6)
#define UDC_EPN_START_TX     (1U << 7)   /* Trigger bulk/int IN packet transmission */

/* EPn_STATUS bits */
#define UDC_EPN_STA_IN_END   (1U << 0)
#define UDC_EPN_STA_OUT_RDY  (1U << 1)
#define UDC_EPN_STA_TX_EMPTY (1U << 2)
#define UDC_EPN_STA_STALL    (1U << 3)

static inline uint32_t udc_read(uint32_t off) {
    return mmio_read32(EM1D_USB_UDC_BASE + off);
}

static inline void udc_write(uint32_t off, uint32_t val) {
    mmio_write32(EM1D_USB_UDC_BASE + off, val);
}

void udc_hw_init(void);
void udc_hw_connect(bool enable);
bool udc_hw_vbus_present(void);
bool udc_hw_is_high_speed(void);
void udc_hw_set_address(uint8_t addr);
void udc_hw_ep0_write_fifo(const uint8_t *data, uint16_t len);
uint16_t udc_hw_ep0_read_fifo(uint8_t *data, uint16_t max_len);
void udc_hw_epn_write_fifo(uint8_t epnum, const uint8_t *data, uint16_t len);
uint16_t udc_hw_epn_read_fifo(uint8_t epnum, uint8_t *data, uint16_t max_len);

#ifdef __cplusplus
}
#endif

#endif /* EM1D_UDC_NBU2SS_H */
