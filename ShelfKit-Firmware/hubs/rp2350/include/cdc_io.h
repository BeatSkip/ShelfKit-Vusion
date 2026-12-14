/**
 * @file cdc_io.h
 * @brief The two USB serial ports of the hub (TinyUSB CDC interfaces 0 and 1)
 *
 *   port 0  the 2.4 GHz hub (CC2500): ShelfKit-Server opens it as a hub pane
 *   port 1  the sub-GHz sniffer (CC1101): a terminal for now
 *
 * Output while nobody has the port open (DTR low) is dropped, so a closed port never stalls
 * the radios. A port opened at 1200 baud reboots the RP2350 into its USB bootloader
 * (the Arduino-style "1200 bps touch"), for flashing without the BOOTSEL button.
 */

#ifndef CDC_IO_H
#define CDC_IO_H

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>

#define CDC_HUB24   0
#define CDC_SUBGHZ  1

void cdc_task(void);
bool cdc_connected(uint8_t itf);
/* 1 on the poll where the host raised DTR (port opened), else 0 */
bool cdc_opened(uint8_t itf);
int cdc_getc(uint8_t itf);                  /* -1 when nothing is waiting */
void cdc_write(uint8_t itf, const char *s, unsigned n);
void cdc_puts(uint8_t itf, const char *s);
void cdc_printf(uint8_t itf, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#endif /* CDC_IO_H */
