/**
 * @file usb_cdc.h
 * @brief USB CDC-ACM virtual serial port on the WCH CH552 USB device controller
 *
 * Appears as a standard USB serial port on Windows 10/11, Linux, and macOS with no
 * custom driver. Uses interrupt-driven EP0 control transfers + EP2 bulk IN/OUT.
 */

#ifndef USB_CDC_H
#define USB_CDC_H

#include "ch552.h"

void usb_cdc_init(void);
void usb_cdc_detach(void);              /* disconnect D+ pull-up before bootloader jump */
uint8_t usb_cdc_configured(void);
uint8_t usb_cdc_dtr(void);              /* 1 when host terminal has opened the port */

int16_t usb_cdc_getc(void);             /* -1 when RX ring is empty */
void usb_cdc_putc(uint8_t c);           /* queues byte; drops if not connected or full */
void usb_cdc_puts(const __code char *s); /* write NUL-terminated string from code flash */
void usb_cdc_flush(void);               /* push queued TX bytes onto EP2 IN immediately */
uint16_t usb_cdc_tx_dropped(void);      /* diagnostic count of dropped TX bytes */

/* ISR prototype must be visible in main.c so SDCC emits the vector table jump */
void usb_isr(void) __interrupt(INT_NO_USB);

#endif /* USB_CDC_H */
