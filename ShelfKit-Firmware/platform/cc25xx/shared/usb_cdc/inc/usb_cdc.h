/**
 * @file usb_cdc.h
 * @brief A USB CDC-ACM serial port on the CC2531's USB controller, polled, no interrupts
 *
 * The stick shows up as a plain COM port (Windows 10+ and Linux bind their built-in CDC
 * driver; no .inf needed). Line coding is accepted and ignored: the hub works at any baud
 * rate the host sets. Bytes from the host are only taken from the endpoint when the
 * receive ring has room for a whole packet, so a long host line is flow-controlled by USB
 * itself (NAK) instead of being dropped.
 *
 * Endpoints: EP0 control (32 B), EP2 interrupt IN (CDC notifications, never used),
 * EP4 bulk IN + OUT (64 B).
 */

#ifndef USB_CDC_H
#define USB_CDC_H

#include <stdint.h>

#ifndef USB_VID
#define USB_VID         0x0451  /* Texas Instruments */
#endif
#ifndef USB_PID
#define USB_PID         0x16A8  /* TI's CC2531 CDC id, as TI's own CC2531 serial firmware */
#endif

/* The D+ pull-up switch: P1_0 on TI's CC2531 USB dongle and its copies. On boards with a
 * fixed pull-up resistor driving the pin is harmless. 0xFF = none. */
#ifndef USB_PULLUP_PIN
#define USB_PULLUP_PIN  0x10
#endif

void usb_cdc_init(void);
void usb_cdc_poll(void);                /* call often: from the main loop and while waiting */
int16_t usb_cdc_getc(void);             /* -1 when nothing is waiting */
uint8_t usb_cdc_waiting(void);          /* 1 when usb_cdc_getc() has a byte */
void usb_cdc_putc(uint8_t c);           /* buffered; drops when the host stops reading */
uint8_t usb_cdc_configured(void);
uint8_t usb_cdc_dtr(void);              /* 1 while a terminal holds the port open */

#endif /* USB_CDC_H */
