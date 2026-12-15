/**
 * @file radio.h
 * @brief What the hub needs from a radio: one addressed packet in, one packet out
 *
 * On air, after the radio's own length byte (the platform/cc25xx/shared/cc_rf layout, which every
 * ShelfKit radio port keeps):
 *   [0] dst node id lo  [1] dst node id hi  [2] network id  [3..] ShelfLink frame
 */

#ifndef RADIO_H
#define RADIO_H

#include <stdbool.h>
#include <stdint.h>

#define RADIO_ADDR_LEN  3
#define RADIO_MAX_DATA  37      /* SL_HDR_LEN + SL_MAX_PAYLOAD (32) */

struct radio_pkt {
    uint16_t dst;
    uint8_t net;
    uint8_t len;                /* bytes in data[] */
    int8_t rssi;                /* dBm */
    uint8_t lqi;
    const uint8_t *data;
};

struct radio {
    const char *name;           /* in the hub banner: chip=<name> */
    unsigned channel;           /* in the hub banner: ch=<n> */
    void *ctx;
    /* false when the chip did not answer */
    bool (*init)(struct radio *r);
    /* a packet for (node, net), or NULL; valid until the next poll or send */
    const struct radio_pkt *(*poll)(struct radio *r, uint16_t node, uint8_t net);
    /* one packet, then back to receive; false on a timeout */
    bool (*send)(struct radio *r, uint16_t dst, uint8_t net, const uint8_t *data, uint8_t len);
    uint32_t crc_err, overflows;
};

/* The CC2500 on the PHY of platform/cc25xx/shared/cc_rf (CC2510 tags) */
void cc2500_radio(struct radio *r);

#endif /* RADIO_H */
