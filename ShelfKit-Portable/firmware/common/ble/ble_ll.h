/**
 * @file ble_ll.h
 * @brief Minimal Bluetooth LE link layer, peripheral role, one connection (no radio code)
 *
 * Everything here is plain C without hardware access, so tests/ runs it on a PC against a
 * simulated phone. The radio port (ganymede/src/ble_radio.c) calls it from its interrupt.
 *
 * Implemented: legacy advertising PDUs, CONNECT_IND, channel selection #1, acknowledgement
 * and flow control, connection and channel map updates, version / feature / ping exchange,
 * termination. Not implemented: encryption, pairing, data length extension, 2M / coded PHY;
 * the phone is told so (empty feature set, LL_UNKNOWN_RSP) and carries on without them.
 */
#ifndef BLE_LL_H
#define BLE_LL_H

#include <stdint.h>
#include <stdbool.h>

#define LL_ADV_AA           0x8E89BED6UL
#define LL_ADV_CRC          0x555555UL

#define LL_PDU_DATA         27u                 /* payload without data length extension */
#define LL_PDU_MAX          (2u + LL_PDU_DATA)
#define LL_ADV_MAX          (2u + 37u)

/* advertising channel PDU types */
#define LL_ADV_IND          0x0u
#define LL_SCAN_REQ         0x3u
#define LL_SCAN_RSP         0x4u
#define LL_CONNECT_IND      0x5u

/* LLID */
#define LL_ID_CONT          1u                  /* L2CAP continuation, or empty */
#define LL_ID_START         2u
#define LL_ID_CTRL          3u

/* why a connection ended (Bluetooth error codes) */
#define LL_END_NONE         0x00u
#define LL_END_TIMEOUT      0x08u
#define LL_END_LOCAL        0x16u
#define LL_END_INSTANT      0x28u
#define LL_END_NOT_ESTAB    0x3Eu

#define LL_RX_RING          8u                  /* powers of two */
#define LL_TX_RING          16u
#define LL_CTRL_RING        4u

struct ll_pdu {
    uint8_t llid;
    uint8_t len;
    uint8_t data[LL_PDU_DATA];
};

struct ll_conn {
    uint32_t aa;
    uint32_t crc_init;
    uint16_t interval;                          /* 1.25 ms units */
    uint16_t latency;
    uint16_t timeout;                           /* 10 ms units */
    uint16_t win_offset;                        /* 1.25 ms units, of the pending transmit window */
    uint8_t  win_size;                          /* 1.25 ms units; 0 = no transmit window */
    uint16_t sca_ppm;                           /* the phone's clock accuracy */

    uint8_t  chm[5];
    uint8_t  hop;
    uint8_t  unmapped;
    uint16_t event;                             /* connection event counter */

    uint8_t  sn, nesn;
    uint8_t  inflight_valid;
    struct ll_pdu inflight;

    uint8_t  upd_pending, chm_pending;
    uint16_t upd_instant, chm_instant;
    uint8_t  upd[9];                            /* WinSize .. Timeout as received */
    uint8_t  chm_new[5];

    uint8_t  version_sent;
    uint8_t  end_after_tx;                      /* the peer's terminate: close once acked */
    uint8_t  term_queued;                       /* our terminate is queued or in flight */
    volatile uint8_t end_reason;                /* non-zero: the connection is over */
};

extern struct ll_conn ll;

/* Reads a CONNECT_IND (the whole PDU, header included). False: malformed, ignore it. */
bool ll_connect(const uint8_t *pdu, uint8_t len);

/* Data channel (0..36) of the next connection event; call exactly once per event. */
uint8_t ll_next_channel(void);

/* Goes to the next connection event. True: a connection update takes effect in it, so the
 * transmit window (win_offset / win_size) and the new interval apply from here on. */
bool ll_next_event(void);

/* A data channel PDU with a good CRC arrived (header included). */
void ll_rx(const uint8_t *pdu, uint8_t len);

/* Builds the PDU to answer with; returns its length, header included. */
uint8_t ll_tx(uint8_t out[LL_PDU_MAX]);

/* Queues LL_TERMINATE_IND. */
void ll_terminate(void);

/* Main-loop side: L2CAP fragments in and out. */
bool ll_rx_pop(struct ll_pdu *out);
uint8_t ll_tx_space(void);
bool ll_tx_push(uint8_t llid, const uint8_t *data, uint8_t len);
bool ll_tx_idle(void);

/* RF channel index (0 = 2402 MHz .. 39 = 2480 MHz) of a link layer channel 0..39. */
uint8_t ll_rf_channel(uint8_t ch);

#endif /* BLE_LL_H */
