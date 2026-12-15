/**
 * @file link.c
 * @brief ShelfLink over one radio, see link.h; a port of platform/cc25xx/shared/shelflink/shelflink.c
 */

#include <string.h>
#include "link.h"
#include "pico/rand.h"
#include "pico/time.h"
#include "sl_proto.h"

enum {
    ST_IDLE,        /* no request in flight                  */
    ST_WAIT,        /* transmitted, waiting for the response */
    ST_BACKOFF      /* no response, waiting to retry         */
};

static uint32_t now_ms(void)
{
    return to_ms_since_boot(get_absolute_time());
}

static uint8_t radio_send(struct link *l, uint16_t dst, const uint8_t *frame, uint8_t len)
{
    if (!l->radio->send(l->radio, dst, l->net, frame, len))
        return SL_ERR_RADIO;
    l->tx_frames++;
    return SL_OK;
}

static void arm(struct link *l, uint32_t ms)
{
    l->deadline_t0 = now_ms();
    l->deadline_ms = ms;
}

static uint8_t dedupe(struct link *l, uint16_t src, uint8_t seq)
{
    unsigned i;

    for (i = 0; i < LINK_PEERS; i++) {
        if (l->peers[i].used && l->peers[i].src == src) {
            if (l->peers[i].seq == seq)
                return 1;
            l->peers[i].seq = seq;
            return 0;
        }
    }
    l->peers[l->peer_next].src = src;
    l->peers[l->peer_next].seq = seq;
    l->peers[l->peer_next].used = 1;
    l->peer_next = (uint8_t)((l->peer_next + 1) % LINK_PEERS);
    return 0;
}

static void finish(struct link *l, uint8_t result, const struct sl_rx *rsp)
{
    l->state = ST_IDLE;
    if (result == SL_OK)
        l->stats.tx_ok++;
    else
        l->stats.tx_fail++;
    l->done_info.result = result;
    l->done_info.attempts = l->attempts;
    l->done_info.rsp = rsp;
    if (l->on_done)
        l->on_done(l, &l->done_info);
}

static void attempt(struct link *l)
{
    l->attempts++;
    if (l->attempts > 1)
        l->req_frame[1] |= SL_F_RETRY;
    l->stats.tx_att++;
    if (radio_send(l, l->req_dst, l->req_frame, l->req_len) != SL_OK)
        l->stats.tx_err++;
    l->state = ST_WAIT;
    arm(l, SL_RSP_TIMEOUT_MS);
}

uint8_t link_init(struct link *l, struct radio *r, uint16_t node, uint8_t net,
                  link_rx_fn on_rx, link_done_fn on_done, void *user)
{
    memset(l, 0, sizeof(*l));
    l->radio = r;
    l->node = node;
    l->net = net;
    l->on_rx = on_rx;
    l->on_done = on_done;
    l->user = user;
    l->state = ST_IDLE;
    l->seq = (uint8_t)get_rand_32();
    return r->init(r) ? SL_OK : SL_ERR_RADIO;
}

uint8_t link_busy(const struct link *l)
{
    return l->state != ST_IDLE;
}

uint8_t link_send(struct link *l, uint16_t dst, uint8_t type, const uint8_t *payload, uint8_t len)
{
    if (l->state != ST_IDLE)
        return SL_ERR_BUSY;
    if (type != SL_T_POLL && type != SL_T_DATA)
        return SL_ERR_INVALID;
    l->seq++;
    l->req_len = sl_frame_build(l->req_frame, type, 0, l->node, l->seq, payload, len);
    if (!l->req_len)
        return SL_ERR_INVALID;
    l->req_dst = dst;
    l->attempts = 0;
    l->stats.tx_req++;
    attempt(l);
    return SL_OK;
}

uint8_t link_reply(struct link *l, const struct sl_rx *to, uint8_t type, const uint8_t *payload, uint8_t len)
{
    uint8_t n = sl_frame_build(l->rsp_frame, type, 0, l->node, to->seq, payload, len);

    if (!n)
        return SL_ERR_INVALID;
    if (radio_send(l, to->src, l->rsp_frame, n) != SL_OK) {
        l->stats.tx_err++;
        return SL_ERR_RADIO;
    }
    return SL_OK;
}

static void handle_rx(struct link *l, const struct radio_pkt *p)
{
    struct sl_rx *rx = &l->rx_info;

    if (!sl_frame_parse(p->data, p->len, rx)) {
        l->stats.rx_bad++;
        return;
    }
    rx->rssi = p->rssi;
    rx->dup = 0;

    switch (rx->type) {
    case SL_T_POLL_RSP:
    case SL_T_ACK:
        if (l->state != ST_IDLE && rx->src == l->req_dst && rx->seq == l->seq) {
            l->stats.rx_ok++;
            finish(l, SL_OK, rx);
        } else {
            l->stats.rx_stray++;
        }
        break;

    default:        /* POLL, DATA */
        l->stats.rx_ok++;
        rx->dup = dedupe(l, rx->src, rx->seq);
        if (rx->dup)
            l->stats.rx_dup++;
        if (rx->type == SL_T_DATA) {
            /* answered before the application sees it, duplicates included */
            link_reply(l, rx, SL_T_ACK, NULL, 0);
            if (rx->dup)
                break;
        }
        if (l->on_rx)
            l->on_rx(l, rx);
        break;
    }
}

void link_poll(struct link *l)
{
    const struct radio_pkt *p = l->radio->poll(l->radio, l->node, l->net);
    uint32_t ms;

    if (p)
        handle_rx(l, p);

    if (l->state == ST_IDLE || now_ms() - l->deadline_t0 < l->deadline_ms)
        return;
    if (l->state == ST_WAIT) {
        if (l->attempts >= SL_MAX_ATTEMPTS) {
            finish(l, SL_ERR_NORESPONSE, NULL);
            return;
        }
        ms = 5 + get_rand_32() % ((uint32_t)SL_BACKOFF_MS * l->attempts + 1);
        l->state = ST_BACKOFF;
        arm(l, ms);
    } else {
        attempt(l);
    }
}
