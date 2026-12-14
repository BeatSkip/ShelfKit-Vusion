#ifndef SHELFRADIO_H
#define SHELFRADIO_H

#include <libmftypes.h>

/*
 * Radio profiles: which channel, transmit power and coding the AX5043 uses. Hub and tag must
 * run the same profile to hear each other. Profile 0 is the original AX-RadioLAB setup
 * (868.3 MHz, 15 dBm, rate-1/2 FEC, 112-bit preamble): every tag before 1.1.0-63 runs it,
 * and a tag falls back to it when it loses the hub on another one.
 *
 *   0  868.300 MHz  15 dBm  FEC   868.0-868.6 MHz sub-band, 1 % duty cycle (shared with LoRaWAN uplinks)
 *   1  869.525 MHz  15 dBm  FEC   869.4-869.65 MHz, 10 %, 500 mW allowed (LoRaWAN downlink / Meshtastic channel)
 *   2  869.850 MHz   6 dBm  FEC   869.7-870.0 MHz, no duty-cycle limit at <= 5 mW
 *   3  869.525 MHz  15 dBm  fast  as 1, uncoded with a 64-bit preamble: ~2.5x less air time
 *   4  869.850 MHz   6 dBm  fast  as 2, uncoded
 *   5  868.100 MHz  15 dBm  FEC   1 %, a second hub in the original sub-band
 *   6  868.500 MHz  15 dBm  FEC   1 %, a third
 *
 * Select BEFORE axradio_init() (sl_init); the register writes and the channel set-up after a
 * deep-sleep wake read these values, so a running node switches with a re-init.
 */
#define SHELF_RADIO_PROFILES    7

extern uint8_t __xdata shelf_radio_profile;     /* the one in use */
extern uint8_t __xdata shelf_radio_fec;         /* AX5043_REG_FEC */
extern uint8_t __xdata shelf_radio_addrcfg;     /* AX5043_REG_PKTADDRCFG */
extern uint16_t __xdata shelf_radio_txpwr;      /* AX5043_REG_TXPWRCOEFFB */

/* 1 = selected, 0 = no such profile (nothing changed) */
uint8_t shelf_radio_select(uint8_t p) __reentrant;

#endif /* SHELFRADIO_H */
