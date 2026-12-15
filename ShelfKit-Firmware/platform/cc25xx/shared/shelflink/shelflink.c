/**
 * @file shelflink.c
 * @brief ShelfLink on the CC2510 radio: same API and behaviour as platform/ax8052/shared/shelflink
 *
 * Frame format, retries, back-off, duplicate filtering and the automatic ACK are the ones
 * documented in Documentation/wireless-link.md; only the transport differs (cc_rf instead of
 * the AX5043 engine, deadlines polled from sl_poll() instead of wtimer callbacks).
 */

#include <stdint.h>
#include "cc_hal.h"
#include "cc_rf.h"
#include "sl_cc.h"
#include "sl_proto.h"

struct sl_stats __xdata sl_stats;
uint32_t __xdata sl_tx_frames;

enum {
    ST_IDLE,        /* no request in flight                  */
    ST_WAIT,        /* transmitted, waiting for the response */
    ST_BACKOFF      /* no response, waiting to retry         */
};

static uint8_t __xdata state;
static uint8_t __xdata attempts;
static uint8_t __xdata seq;
static uint16_t __xdata node_id;
static uint8_t __xdata net_id;
static uint16_t __xdata req_dst;
static uint8_t __xdata req_len;
static uint8_t __xdata req_frame[SL_HDR_LEN + SL_MAX_PAYLOAD];
static uint8_t __xdata rsp_frame[SL_HDR_LEN + SL_MAX_PAYLOAD];
static struct sl_rx __xdata rx_info;
static struct sl_done __xdata done_info;
static uint16_t __xdata deadline_t0;
static uint16_t __xdata deadline_ms;
static sl_rx_handler on_rx;
static sl_done_handler on_done;

static uint8_t radio_send(uint16_t dst, const uint8_t __xdata *frame, uint8_t len)
{
    if (cc_rf_send(dst, net_id, frame, len))
        return SL_ERR_RADIO;
    sl_tx_frames++;
    return SL_OK;
}

static void arm(uint16_t ms)
{
    deadline_t0 = cc_ms();
    deadline_ms = ms;
}

static void finish(uint8_t result, const struct sl_rx __xdata *rsp)
{
    state = ST_IDLE;
    if (result == SL_OK)
        sl_stats.tx_ok++;
    else
        sl_stats.tx_fail++;
    done_info.result = result;
    done_info.attempts = attempts;
    done_info.rsp = rsp;
    if (on_done)
        on_done(&done_info);
}

static void attempt(void)
{
    attempts++;
    if (attempts > 1)
        req_frame[1] |= SL_F_RETRY;
    sl_stats.tx_att++;
    if (radio_send(req_dst, req_frame, req_len) != SL_OK)
        sl_stats.tx_err++;
    state = ST_WAIT;
    arm(SL_RSP_TIMEOUT_MS);
}

uint8_t sl_init(uint16_t id, uint8_t net, sl_rx_handler rx_handler, sl_done_handler done_handler)
{
    uint8_t r;

    node_id = id;
    net_id = net;
    on_rx = rx_handler;
    on_done = done_handler;
    state = ST_IDLE;
    sl_dedupe_reset();
    r = cc_rf_init();
    cc_rf_set_local(id, net);
    seq = (uint8_t)cc_random();
    return r ? SL_ERR_RADIO : SL_OK;
}

uint8_t sl_set_local(uint16_t id, uint8_t net)
{
    node_id = id;
    net_id = net;
    cc_rf_set_local(id, net);
    return 0;
}

uint8_t sl_busy(void)
{
    return state != ST_IDLE;
}

uint8_t sl_send(uint16_t dst, uint8_t type, const uint8_t __xdata *payload, uint8_t len)
{
    if (state != ST_IDLE)
        return SL_ERR_BUSY;
    if (type != SL_T_POLL && type != SL_T_DATA)
        return SL_ERR_INVALID;
    seq++;
    req_len = sl_frame_build(req_frame, type, 0, node_id, seq, payload, len);
    if (!req_len)
        return SL_ERR_INVALID;
    req_dst = dst;
    attempts = 0;
    sl_stats.tx_req++;
    attempt();
    return SL_OK;
}

uint8_t sl_reply(const struct sl_rx __xdata *to, uint8_t type, const uint8_t __xdata *payload, uint8_t len)
{
    uint8_t n = sl_frame_build(rsp_frame, type, 0, node_id, to->seq, payload, len);

    if (!n)
        return SL_ERR_INVALID;
    if (radio_send(to->src, rsp_frame, n) != SL_OK) {
        sl_stats.tx_err++;
        return SL_ERR_RADIO;
    }
    return SL_OK;
}

static void handle_rx(const struct cc_rf_pkt __xdata *p)
{
    if (!sl_frame_parse(p->data, p->len, &rx_info)) {
        sl_stats.rx_bad++;
        return;
    }
    rx_info.rssi = p->rssi;
    rx_info.dup = 0;

    switch (rx_info.type) {
    case SL_T_POLL_RSP:
    case SL_T_ACK:
        if (state != ST_IDLE && rx_info.src == req_dst && rx_info.seq == seq) {
            sl_stats.rx_ok++;
            finish(SL_OK, &rx_info);
        } else {
            sl_stats.rx_stray++;
        }
        break;

    default:        /* POLL, DATA */
        sl_stats.rx_ok++;
        rx_info.dup = sl_dedupe(rx_info.src, rx_info.seq);
        if (rx_info.dup)
            sl_stats.rx_dup++;
        if (rx_info.type == SL_T_DATA) {
            /* answered before the application sees it, duplicates included */
            sl_reply(&rx_info, SL_T_ACK, 0, 0);
            if (rx_info.dup)
                break;
        }
        if (on_rx)
            on_rx(&rx_info);
        break;
    }
}

void sl_poll(void)
{
    const struct cc_rf_pkt __xdata *p = cc_rf_poll();
    uint16_t ms;

    if (p)
        handle_rx(p);

    if (state == ST_IDLE || (uint16_t)(cc_ms() - deadline_t0) < deadline_ms)
        return;
    if (state == ST_WAIT) {
        if (attempts >= SL_MAX_ATTEMPTS) {
            finish(SL_ERR_NORESPONSE, 0);
            return;
        }
        ms = 5 + (uint16_t)(cc_random() % ((uint16_t)SL_BACKOFF_MS * attempts + 1));
        state = ST_BACKOFF;
        arm(ms);
    } else {
        attempt();
    }
}
