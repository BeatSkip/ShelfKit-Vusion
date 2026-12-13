/**
 * @file board.h
 * @brief SES-imagotag V300 7.4" BWRY (PCB RFRTx026D, EFR32FG22C121 QFN40)
 *
 * Pins from the OpenEPaperLink port for this board (dovjonu, bench-verified) and
 * TenOfNine's continuity measurements; not yet checked on our own tags. Details and
 * sources: Documentation/ses-imagotag-v300-7.4.md. Pins are port + pin
 * (gpioPortA = 0, B = 1, C = 2, D = 3), the way emlib's GPIO_PinModeSet() takes them.
 */

#ifndef BOARD_H
#define BOARD_H

#define BOARD_NAME          "SES-imagotag V300 7.4 BWRY (RFRTx026D)"

/* LEDs, active high; they only light while BOARD_LED_PUMP toggles at 1..10 kHz */
#define BOARD_LED_PORT      1           /* green PB01 */
#define BOARD_LED_PIN       1
#define BOARD_LED_RED_PIN   2           /* PB02 */
#define BOARD_LED_BLUE_PIN  3           /* PB03 */
#define BOARD_LED_WHITE_PIN 4           /* PB04 */
#define BOARD_LED_PUMP_PORT 2           /* PC07, TIMER0 PWM ~5 kHz */
#define BOARD_LED_PUMP_PIN  7

/* E-paper: Pervasive Displays E2741QS0B3, BWRY "Medium", 2 bits per pixel, one plane */
#define BOARD_EPD_WIDTH     480         /* native scan; 800 x 480 landscape */
#define BOARD_EPD_HEIGHT    800
#define BOARD_EPD_COLOURS   4           /* black / white / yellow / red */
#define BOARD_EPD_PORT      2           /* all on port C except BUSY */
#define BOARD_EPD_SDA_PIN   0           /* PC00, USART0, bidirectional for OTP reads */
#define BOARD_EPD_SCK_PIN   1           /* PC01 */
#define BOARD_EPD_CS_PIN    2           /* PC02, active low */
#define BOARD_EPD_DC_PIN    3           /* PC03, low = command */
#define BOARD_EPD_RST_PIN   4           /* PC04, active low */
#define BOARD_EPD_PWR_PIN   6           /* PC06, P-MOSFET: low = on */
#define BOARD_EPD_BUSY_PORT 0           /* PA07, high = ready */
#define BOARD_EPD_BUSY_PIN  7

/* SPI NOR flash, 1 MB, USART1 */
#define BOARD_FLASH_MOSI    0x10        /* port << 4 | pin: PB00 */
#define BOARD_FLASH_SCK     0x00        /* PA00 */
#define BOARD_FLASH_MISO    0x04        /* PA04 */
#define BOARD_FLASH_CS      0x05        /* PA05, active low */
#define BOARD_FLASH_PWR     0x06        /* PA06, low = on */

/* NFC: NXP NTAG I2C at 7-bit address 0x55 */
#define BOARD_HAS_NFC       1
#define BOARD_NFC_PWR       0x25        /* PC05, high = on, 10 ms warm-up */
#define BOARD_NFC_SDA       0x32        /* PD02, I2C0 */
#define BOARD_NFC_SCL       0x33        /* PD03 */

#endif /* BOARD_H */
