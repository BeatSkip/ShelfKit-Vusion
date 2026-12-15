/**
 * @file hub_config.h
 * @brief Pins and radio settings of the RP2350 hub. Every value can be overridden with
 *        -D on the cmake line (cmake -DHUB_DEFINES="CC2500_CS=17;LED_PIN=16" ...).
 *
 * Default wiring (Raspberry Pi Pico 2; the same GPIO numbers exist on an RP2350-Zero):
 *
 *   CC2500 (2.4 GHz)  on SPI0          CC1101 (sub-GHz) on SPI1
 *     SCK   GP2                          SCK   GP10
 *     MOSI  GP3   (module SI)            MOSI  GP11  (module SI)
 *     MISO  GP4   (module SO / GDO1)     MISO  GP12  (module SO / GDO1)
 *     CSn   GP5                          CSn   GP13
 *     GDO0  GP6   (optional, unused)     GDO0  GP14  (optional, unused)
 *     GDO2  GP7   (optional, unused)     GDO2  GP15  (optional, unused)
 *   VCC 3.3 V (3V3 OUT), GND. Both chips are 3.3 V only: never 5 V.
 *
 *   Debug UART (pico_stdio): TX GP0, RX GP1, 115200.
 *   LED: GP25 on a Pico 2 (activity flash on every tag poll).
 *
 * The driver polls the chips over SPI (MARCSTATE, RXBYTES), so GDO0/GDO2 do not have to be
 * wired. A module with an external PA/LNA (e.g. "CC2500 + RFX2401C") switches it from GDO0 /
 * GDO2: set CC2500_IOCFG0 / CC2500_IOCFG2 to what the module's schematic asks for.
 */

#ifndef HUB_CONFIG_H
#define HUB_CONFIG_H

/* ── CC2500, 2.4 GHz hub for the CC2510 tags (SES-imagotag G1) ──────────── */
#ifndef CC2500_SPI
#define CC2500_SPI      spi0
#endif
#ifndef CC2500_SCK
#define CC2500_SCK      2
#endif
#ifndef CC2500_MOSI
#define CC2500_MOSI     3
#endif
#ifndef CC2500_MISO
#define CC2500_MISO     4
#endif
#ifndef CC2500_CS
#define CC2500_CS       5
#endif
#ifndef CC2500_IOCFG2
#define CC2500_IOCFG2   0x29    /* CHIP_RDYn (reset default) */
#endif
#ifndef CC2500_IOCFG0
#define CC2500_IOCFG0   0x06    /* high from sync word to end of packet */
#endif
/* Channel and power must match jupiter/io (platform/cc25xx/shared/cc_rf/inc/cc_rf.h) */
#ifndef CC2500_CHANNEL
#define CC2500_CHANNEL  125     /* 2400 MHz + 125 x 199.95 kHz = 2424.99 MHz */
#endif
#ifndef CC2500_PA
#define CC2500_PA       0xFE    /* PATABLE: about 0 dBm (0xFF = +1 dBm max) */
#endif

/* ── CC1101, sub-GHz sniffer for the Axsem (AX5043) fleet ───────────────── */
#ifndef CC1101_SPI
#define CC1101_SPI      spi1
#endif
#ifndef CC1101_SCK
#define CC1101_SCK      10
#endif
#ifndef CC1101_MOSI
#define CC1101_MOSI     11
#endif
#ifndef CC1101_MISO
#define CC1101_MISO     12
#endif
#ifndef CC1101_CS
#define CC1101_CS       13
#endif
#ifndef CC1101_PROFILE
#define CC1101_PROFILE  3       /* Documentation/radio-profiles.md: 3 = 869.525 MHz, uncoded */
#endif

/* ── both ───────────────────────────────────────────────────────────────── */
#ifndef CCX_SPI_HZ
#define CCX_SPI_HZ      4000000 /* CC1101/CC2500: 6.5 MHz max for burst access, 9 MHz single */
#endif
#ifndef LED_PIN
#define LED_PIN         25      /* -1 = no LED */
#endif
#ifndef LED_ACTIVE_HIGH
#define LED_ACTIVE_HIGH 1
#endif
#define LED_PULSE_MS    50
#define LED_BOOT_MS     250

/* Hub identity: the same as every ShelfKit hub (common/shelflink) */
#define SHELF_NODE_ID   0x0001u
#define SHELF_NET_ID    0x5A

#endif /* HUB_CONFIG_H */
