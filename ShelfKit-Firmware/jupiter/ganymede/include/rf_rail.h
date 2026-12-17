/**
 * @file rf_rail.h
 * @brief EFR32FG22 IEEE 802.15.4 radio driver (RAIL) matching probes/juno (CC2531)
 *
 * PHY: IEEE 802.15.4 O-QPSK 250 kbit/s, channel 25 (2475 MHz), PAN 0x5300 | net,
 * plain data frames (FCF 0x8841), 16-bit dst/src addresses, no 802.15.4 ACKs.
 */

#ifndef RF_RAIL_H
#define RF_RAIL_H

#include <stdint.h>
#include <stdbool.h>

#ifndef RF_RAIL_CHANNEL
#define RF_RAIL_CHANNEL     25u
#endif
#define RF_RAIL_PAN_BASE    0x5300u
#define RF_RAIL_MAX_DATA    64u

struct rf_pkt {
    uint16_t dst;
    uint16_t src;
    uint8_t  net;
    uint8_t  len;
    int8_t   rssi;
    const uint8_t *data;
};

/* Initialises RAIL for 2.4 GHz IEEE 802.15.4 on RF_RAIL_CHANNEL and starts RX.
 * Returns 0 on success, non-zero error code on failure. */
uint8_t rf_rail_init(void);

void    rf_rail_set_local(uint16_t node_id, uint8_t net_id);

/* Polls for a received ShelfLink frame addressed to (my_id, my_net).
 * Returns pointer valid until the next rf_rail_poll() call, or NULL. */
const struct rf_pkt *rf_rail_poll(void);

/* Sends one 802.15.4 data frame carrying `data[0..len-1]` to `dst` on `net`
 * and returns to RX. Returns 0 on success. */
uint8_t rf_rail_send(uint16_t dst, uint8_t net, const uint8_t *data, uint8_t len);

/* Radio off (IDLE) before sleep or display refresh, and back to RX. */
void    rf_rail_idle(void);
void    rf_rail_listen(void);

#if SHELF_PORTABLE
/* ShelfKit-Portable: lends the radio to the Bluetooth driver between check-ins. Until it is
 * given back, rf_rail_idle() and rf_rail_listen() do nothing and events go to BLE. */
#include "rail.h"
RAIL_Handle_t rf_rail_borrow(void);
uint8_t rf_rail_give_back(void);
uint8_t rf_rail_power(void);
void    ble_radio_event(RAIL_Handle_t handle, RAIL_Events_t events);    /* ble_radio.c */
#endif

/* Live diagnostic counters */
extern volatile uint32_t rf_rx_raw;
extern volatile uint32_t rf_rx_ok;
extern volatile uint32_t rf_rx_crc_err;
extern volatile uint32_t rf_tx_ok;
extern volatile uint32_t rf_tx_err;
extern volatile uint32_t rf_assert_code;

#endif /* RF_RAIL_H */
