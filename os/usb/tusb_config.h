#ifndef OS_TUSB_CONFIG_H
#define OS_TUSB_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

/* TinyUSB configuration for Olympus DM-5 / LS-100 (EM1-D512, Eclipse ThreadX) */
#define CFG_TUSB_MCU                OPT_MCU_NONE
#define TUP_DCD_ENDPOINT_MAX        4
#define CFG_TUSB_OS                 OPT_OS_THREADX
#define CFG_TUSB_RHPORT0_MODE       (OPT_MODE_DEVICE | OPT_MODE_HIGH_SPEED)
#define CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_ALIGN          __attribute__((aligned(4)))

#define CFG_TUD_ENABLED             1
#define CFG_TUD_MAX_SPEED           OPT_MODE_HIGH_SPEED
#define CFG_TUD_ENDPOINT0_SIZE      64

/* Device classes: CDC-ACM for USB serial logging & interactive debug shell */
#define CFG_TUD_CDC                 1
#define CFG_TUD_MSC                 0
#define CFG_TUD_HID                 0
#define CFG_TUD_MIDI                0
#define CFG_TUD_VENDOR              0

#define CFG_TUD_CDC_RX_BUFSIZE      2048
#define CFG_TUD_CDC_TX_BUFSIZE      4096
#define CFG_TUD_CDC_EP_BUFSIZE      512

/* Non-Olympus open-source test VID/PID (pid.codes test range) */
#define OS_USB_VID                  0x1209U
#define OS_USB_PID                  0x0001U

#ifdef __cplusplus
}
#endif

#endif /* OS_TUSB_CONFIG_H */
