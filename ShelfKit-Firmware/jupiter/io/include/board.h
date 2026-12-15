/**
 * @file board.h
 * @brief SES-imagotag G1 4.4" BWR (PCB RFRTx006H): CC2510F32 + LPC1114 display co-processor
 *
 * The panel is not on the CC2510: an NXP LPC1114F/302 (with its own MX25V8006E flash) drives
 * the 400x300 BWR e-paper and takes the picture over a 5-wire link, see
 * platform/cc25xx/shared/g1epd/inc/g1epd.h and Documentation/fleet/io.md.
 *
 * PIN STATUS: UNVERIFIED. The values below are the first hypothesis of the pin finder
 * (jupiter/io-probe), from a visual trace of atc1441's annotated board photo. Replace them with
 * what `shelfkit-io-probe` prints ("*** FOUND ...") or what a continuity test shows, then
 * remove this warning. Pins are (port << 4) | bit, as in cc_gpio.h.
 */

#ifndef BOARD_H
#define BOARD_H

#define BOARD_NAME          "SES-imagotag G1 4.4 BWR (RFRTx006H)"

/* Display co-processor link. TODO(board): confirm with jupiter/io-probe */
#define BOARD_G1_EN         0x00        /* P0_0, bridged to P1_0 on atc1441's board */
#define BOARD_G1_EN2        0x10        /* P1_0 */
#define BOARD_G1_EN_ON      1           /* atc1441 drives EN high to power the LPC1114 */
#define BOARD_G1_CS         0x01        /* P0_1 */
#define BOARD_G1_CLK        0x05        /* P0_5 (USART0 alt.1 SCK) - or P1_5 */
#define BOARD_G1_MOSI       0x03        /* P0_3 (USART0 alt.1 MO)  - or P1_6 */
#define BOARD_G1_BUSY       0x12        /* P1_2, high while busy */

#define BOARD_EPD_WIDTH     400
#define BOARD_EPD_HEIGHT    300
#define BOARD_EPD_COLOURS   3           /* black / white / red; red plane is sent first */

/* 32.768 kHz crystal on P2_3 / P2_4 (sleep timer). Debug: P2_1 = DD, P2_2 = DC. */

/* Status LED, NFC: unknown on this board. TODO(board) */
#define BOARD_LED_PORT      P1
#define BOARD_LED_DIR       P1DIR
#define BOARD_LED_BIT       0x02        /* placeholder, not a known LED */
#define BOARD_HAS_NFC       0

#endif /* BOARD_H */
