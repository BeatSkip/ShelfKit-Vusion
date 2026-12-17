/**
 * @file ble_radio.h
 * @brief BLE link layer timing on the EFR32FG22 radio, through RAIL's BLE PHY
 */
#ifndef BLE_RADIO_H
#define BLE_RADIO_H

#include <stdint.h>
#include <stdbool.h>

/* The GAP data this tag advertises. */
struct ble_adv {
    uint8_t addr[6];                            /* static random address, little endian */
    uint8_t adv[31],  adv_len;
    uint8_t rsp[31],  rsp_len;
};

/* Takes the radio over from 802.15.4 (0 = ok), and gives it back. */
uint8_t ble_radio_start(const struct ble_adv *adv);
void    ble_radio_stop(void);

/* One advertising event on channels 37, 38 and 39; returns when it is over (about 4 ms).
 * True: a phone connected. */
bool    ble_radio_advertise(void);

bool    ble_radio_connected(void);

/* Call from the main loop while connected: ends a connection whose radio events stopped. */
void    ble_radio_tick(void);

/* Counters for the debugger. */
struct ble_diag {
    uint32_t adv_events, scan_reqs, connects, conn_events, missed, rx, crc_err, tx, tx_err, late;
    uint8_t  last_end;                          /* LL_END_* or the phone's reason */
    uint8_t  start_err;
};
extern volatile struct ble_diag ble_diag;

#endif /* BLE_RADIO_H */
