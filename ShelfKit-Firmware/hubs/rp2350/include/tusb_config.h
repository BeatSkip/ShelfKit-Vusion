#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

/* Device stack only, full speed; Pico SDK sets CFG_TUSB_MCU and the RHPort */
#ifndef CFG_TUSB_OS
#define CFG_TUSB_OS             OPT_OS_PICO
#endif
#define CFG_TUD_ENABLED         1
#define CFG_TUSB_RHPORT0_MODE   OPT_MODE_DEVICE
#define CFG_TUD_ENDPOINT0_SIZE  64

/* two CDC ACM ports: 0 = 2.4 GHz hub, 1 = sub-GHz sniffer */
#define CFG_TUD_CDC             2
#define CFG_TUD_MSC             0
#define CFG_TUD_HID             0
#define CFG_TUD_MIDI            0
#define CFG_TUD_VENDOR          0

/* a B line is ~1 KB of hex: let it land in one go */
#define CFG_TUD_CDC_RX_BUFSIZE  2048
#define CFG_TUD_CDC_TX_BUFSIZE  2048
#define CFG_TUD_CDC_EP_BUFSIZE  64

#endif /* TUSB_CONFIG_H */
