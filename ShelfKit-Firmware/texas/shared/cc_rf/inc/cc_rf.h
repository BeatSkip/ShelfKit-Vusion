/**
 * @file cc_rf.h
 * @brief CC2510 / CC2531 2.4 GHz radio: one packet in, one packet out, through DMA
 *
 * PHY (both ends must match, see cc_rf.c for the registers):
 *   base 2400.000 MHz + CC_RF_CHANNEL x 199.95 kHz, 250 kbit/s MSK, 4-byte preamble,
 *   30/32 sync word D3 91, data whitening, variable length, hardware CRC-16
 *
 * On air, after the radio's own length byte:
 *   [0] dst node id lo  [1] dst node id hi  [2] network id  [3..] ShelfLink frame
 * The CC2510 filters on one address byte at most, so the three-byte address is checked
 * in software (cc_rf_poll drops frames for other nodes or networks).
 *
 * The receiver is left armed between packets. A received packet is collected by DMA
 * channel 0 while the CPU does other things, so a slow main loop (a UART log line) costs at
 * most the packets that arrive while the previous one is still unread.
 */

#ifndef CC_RF_H
#define CC_RF_H

#include <stdint.h>

#ifdef CC253X
/* CC2530/CC2531 (cc2531_rf.c): IEEE 802.15.4 O-QPSK 250 kbit/s, channels 11..26.
 * On air: a standard 802.15.4 data frame, so any 802.15.4 radio (EFR32 RAIL, nRF52840,
 * a sniffer) can take part:
 *   FCF 41 88 (data, PAN id compression, short addresses), sequence number,
 *   dst PAN = CC_RF_PAN_BASE | net (LE), dst short = node id (LE), src short = own id (LE),
 *   ShelfLink frame, FCS (CRC-16, hardware)
 * No 802.15.4 ACKs: ShelfLink does its own acknowledgements and retries. */
#define CC_RF_NAME      "cc2531"
#ifndef CC_RF_CHANNEL
#define CC_RF_CHANNEL   25      /* 2475 MHz: above Wi-Fi channel 11 in most countries */
#endif
#ifndef CC_RF_PA
#define CC_RF_PA        0xF5    /* TXPOWER: +4.5 dBm on the CC2531 */
#endif
#define CC_RF_PAN_BASE  0x5300
#else
#define CC_RF_NAME      "cc2510"
#ifndef CC_RF_CHANNEL
#define CC_RF_CHANNEL   125     /* 2424.99 MHz: between Wi-Fi channels 1 and 6 */
#endif
#ifndef CC_RF_PA
#define CC_RF_PA        0xFE    /* PA_TABLE0, about 0 dBm (0xFF = +1 dBm max) */
#endif
#endif

#define CC_RF_ADDR_LEN  3
#define CC_RF_MAX_DATA  37      /* SL_HDR_LEN + SL_MAX_PAYLOAD */

struct cc_rf_pkt {
    uint16_t dst;
    uint8_t net;
    uint8_t len;                /* bytes in data[] */
    int8_t rssi;                /* dBm */
    uint8_t lqi;
    const uint8_t __xdata *data;
};

/* Returns 0, or 1 when the radio did not answer (PARTNUM/VERSION unexpected). */
uint8_t cc_rf_init(void);
void cc_rf_set_local(uint16_t node_id, uint8_t net_id);

/* A received packet for this node, or 0. The packet stays valid until the next call to
 * cc_rf_poll or cc_rf_send. Call it from the main loop as often as possible. */
const struct cc_rf_pkt __xdata *cc_rf_poll(void);

/* Sends one packet and returns to receive. Blocks for the air time (~2 ms for a full frame).
 * Returns 0 when it went out, 1 on a timeout. */
uint8_t cc_rf_send(uint16_t dst, uint8_t net, const uint8_t __xdata *data, uint8_t len);

/* Radio off (IDLE, no RX armed) before a sleep, and back to receive. cc_rf_send()
 * also returns to receive by itself. CC2510 only. */
void cc_rf_idle(void);
void cc_rf_listen(void);

/* Counters for the log */
extern uint16_t __xdata cc_rf_crc_err;
extern uint16_t __xdata cc_rf_overflows;

#endif /* CC_RF_H */
