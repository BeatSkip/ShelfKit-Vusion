/**
 * @file link.h
 * @brief ShelfLink (common/shelflink/inc/shelflink.h) for one radio of the RP2350 hub
 *
 * The behaviour of platform/cc25xx/shared/shelflink/shelflink.c - retries, back-off, duplicate filter,
 * automatic ACK of DATA - with the state in a struct, so each radio of the hub keeps its own
 * link (its own sequence numbers and duplicate filter). Frames are built and parsed by
 * common/shelflink/sl_proto.c; the types and constants are shelflink.h's.
 */

#ifndef LINK_H
#define LINK_H

#include <stdint.h>
#include "radio.h"
#include "shelflink.h"

#define LINK_PEERS  32          /* senders the duplicate filter remembers (the hub hears the fleet) */

struct link;
typedef void (*link_rx_fn)(struct link *l, const struct sl_rx *rx);
typedef void (*link_done_fn)(struct link *l, const struct sl_done *done);

struct link {
    struct radio *radio;
    uint16_t node;
    uint8_t net;
    link_rx_fn on_rx;
    link_done_fn on_done;
    void *user;

    uint8_t state, attempts, seq;
    uint16_t req_dst;
    uint8_t req_len;
    uint8_t req_frame[SL_HDR_LEN + SL_MAX_PAYLOAD];
    uint8_t rsp_frame[SL_HDR_LEN + SL_MAX_PAYLOAD];
    struct sl_rx rx_info;
    struct sl_done done_info;
    uint32_t deadline_t0, deadline_ms;

    struct { uint16_t src; uint8_t seq; uint8_t used; } peers[LINK_PEERS];
    uint8_t peer_next;

    struct sl_stats stats;
    uint32_t tx_frames;
};

/* Brings the radio up. Returns SL_OK, or SL_ERR_RADIO when the chip did not answer. */
uint8_t link_init(struct link *l, struct radio *r, uint16_t node, uint8_t net,
                  link_rx_fn on_rx, link_done_fn on_done, void *user);
uint8_t link_send(struct link *l, uint16_t dst, uint8_t type, const uint8_t *payload, uint8_t len);
uint8_t link_reply(struct link *l, const struct sl_rx *to, uint8_t type, const uint8_t *payload, uint8_t len);
uint8_t link_busy(const struct link *l);
/* Receives, answers DATA with an ACK, runs the retry timers; call on every main-loop pass. */
void link_poll(struct link *l);

#endif /* LINK_H */
