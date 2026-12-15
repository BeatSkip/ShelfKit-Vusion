/**
 * @file g1epd.h
 * @brief The SES-imagotag G1 4.4" BWR panel, through its display co-processor
 *
 * The G1 4.4 does not hand the e-paper to the CC2510: an NXP LPC1114 on the same board
 * drives the panel and takes the picture from the CC2510 over a one-way SPI link with a
 * BUSY handshake. Protocol (from atc1441's working ESP32 driver,
 * github.com/atc1441/E-Paper_Pricetags, Imagotag_G1_4.4_BWR/BWR_4.4_Arduino_ESP32/G1_Driver.cpp):
 *
 *   EN high (co-processor power), wait 300 ms
 *   CS high, wait 300 ms, CS low, wait 1 ms
 *   send 0x88, <temperature>        (0x50 nominal; lower = colder = longer drive)
 *   BUSY must now be high, then goes low within ~1 s
 *   300 lines x 50 bytes of the RED plane, then 300 x 50 of the BLACK plane:
 *     after each line wait 1 ms, then for BUSY low (1 s timeout); not after the very last
 *   wait 50 ms, CS high: the refresh starts; wait for BUSY low
 *   EN low, CS low
 * SPI mode 0, MSB first, ~3 MHz max with ~10 us between bytes. Picture 400 x 300, 1 bit per
 * pixel, a 1 bit is black in the black plane and red in the red plane.
 *
 * Pins are given at run time (cc_gpio numbers) so the pin finder and the label share this
 * code. EN may be CC_PIN_NONE when the co-processor is powered all the time; en_on is the
 * level that switches it on.
 */

#ifndef G1EPD_H
#define G1EPD_H

#include <stdint.h>

#define G1_W            400
#define G1_H            300
#define G1_LINE_BYTES   (G1_W / 8)                      /* 50 */
#define G1_PLANE_BYTES  ((uint16_t)G1_LINE_BYTES * G1_H) /* 15000 */
#define G1_TEMP_DEFAULT 0x50

#define G1_OK           0
#define G1_ERR_BUSY_LOW 2       /* BUSY never rose after the start command */
#define G1_ERR_TIMEOUT  1       /* BUSY stayed high */
#define G1_ERR_STATE    3       /* g1_write() outside g1_begin()/g1_end() or past the frame */

struct g1_pins {
    uint8_t en, en_on;
    uint8_t en2;            /* a second pin bridged to EN, switched with it, or CC_PIN_NONE */
    uint8_t cs, clk, mosi, busy;
};

void g1_setup(const struct g1_pins __xdata *pins);
void g1_power(uint8_t on);

/* Wakes the co-processor and sends the start command. wake_ms: the two 300 ms waits
 * (the pin finder shortens them once the co-processor is already up). */
uint8_t g1_begin(uint8_t temperature, uint16_t wake_ms);

/* Streams picture bytes: the red plane, then the black plane, 30000 bytes in all, in any
 * number of calls. Handles the per-line BUSY handshake. */
uint8_t g1_write(const uint8_t __xdata *data, uint16_t n);
uint8_t g1_write_byte(uint8_t b);

/* Starts the refresh and waits for it (timeout_ms), then powers the co-processor down.
 * *refresh_ms gets how long BUSY stayed high. */
uint8_t g1_end(uint16_t timeout_ms, uint16_t __xdata *refresh_ms);

/* Raw byte on the link, no handshake (the pin finder's start command) */
void g1_spi_byte(uint8_t b);

#endif /* G1EPD_H */
