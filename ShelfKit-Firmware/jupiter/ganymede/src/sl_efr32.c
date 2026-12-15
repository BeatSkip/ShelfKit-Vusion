/**
 * @file sl_efr32.c
 * @brief ShelfLink link layer on EFR32FG22 RAIL (same semantics as sl_cc / ax8052)
 */

#include <stdint.h>
#include "sl_efr32.h"
#include "sl_proto.h"
#include "rf_rail.h"
#include "pm.h"
#include "efr32fg22.h"

struct sl_stats sl_stats;
uint32_t sl_tx_frames;

enum {
    ST_IDLE,
    ST_WAIT,
    ST_BACKOFF
};

static uint8_t state;
static uint8_t attempts;
static uint8_t seq;
static uint16_t local_id;
static uint8_t local_net;
static uint16_t req_dst;
static uint8_t req_len;
static uint8_t req_frame[SL_HDR_LEN + SL_MAX_PAYLOAD];
static uint8_t rsp_frame[SL_HDR_LEN + SL_MAX_PAYLOAD];
static struct sl_rx rx_info;
static struct sl_done done_info;
static uint32_t deadline_t0;
static uint32_t deadline_ms;
static sl_rx_handler on_rx;
static sl_done_handler on_done;
static uint32_t rng_state;

static uint16_t next_rand(void)
{
    rng_state = rng_state * 1664525UL + 1013904223UL;
    return (uint16_t)(rng_state >> 16);
}

static uint8_t radio_send(uint16_t dst, const uint8_t *frame, uint8_t len)
{
    if (rf_rail_send(dst, local_net, frame, len)) {
        return SL_ERR_RADIO;
    }
    sl_tx_frames++;
    return SL_OK;
}

static void arm(uint32_t ms)
{
    deadline_t0 = pm_ms();
    deadline_ms = ms;
}

static void finish(uint8_t result, const struct sl_rx *rsp)
{
    state = ST_IDLE;
    if (result == SL_OK) {
        sl_stats.tx_ok++;
    } else {
        sl_stats.tx_fail++;
    }
    done_info.result   = result;
    done_info.attempts = attempts;
    done_info.rsp      = rsp;
    if (on_done) {
        on_done(&done_info);
    }
}

static void attempt(void)
{
    attempts++;
    if (attempts > 1u) {
        req_frame[1] |= SL_F_RETRY;
    }
    sl_stats.tx_att++;
    if (radio_send(req_dst, req_frame, req_len) != SL_OK) {
        sl_stats.tx_err++;
    }
    state = ST_WAIT;
    arm(SL_RSP_TIMEOUT_MS);
}

uint8_t sl_init(uint16_t id, uint8_t net, sl_rx_handler rx_handler, sl_done_handler done_handler)
{
    local_id  = id;
    local_net = net;
    on_rx     = rx_handler;
    on_done   = done_handler;
    state     = ST_IDLE;
    rng_state = DEVINFO_EUI64L ^ pm_ms() ^ 0x534B4C4BUL;
    seq       = (uint8_t)next_rand();
    sl_dedupe_reset();

    uint8_t r = rf_rail_init();
    rf_rail_set_local(id, net);
    return r ? SL_ERR_RADIO : SL_OK;
}

uint8_t sl_set_local(uint16_t id, uint8_t net)
{
    local_id  = id;
    local_net = net;
    rf_rail_set_local(id, net);
    return SL_OK;
}

uint16_t sl_local(void)
{
    return local_id;
}

uint8_t sl_busy(void)
{
    return state != ST_IDLE;
}

uint8_t sl_send(uint16_t dst, uint8_t type, const uint8_t *payload, uint8_t len)
{
    if (state != ST_IDLE) {
        return SL_ERR_BUSY;
    }
    if (type != SL_T_POLL && type != SL_T_DATA) {
        return SL_ERR_INVALID;
    }
    seq++;
    req_len = sl_frame_build(req_frame, type, 0u, local_id, seq, payload, len);
    if (!req_len) {
        return SL_ERR_INVALID;
    }
    req_dst  = dst;
    attempts = 0u;
    sl_stats.tx_req++;
    attempt();
    return SL_OK;
}

uint8_t sl_reply(const struct sl_rx *to, uint8_t type, const uint8_t *payload, uint8_t len)
{
    uint8_t n = sl_frame_build(rsp_frame, type, 0u, local_id, to->seq, payload, len);
    if (!n) {
        return SL_ERR_INVALID;
    }
    if (radio_send(to->src, rsp_frame, n) != SL_OK) {
        sl_stats.tx_err++;
        return SL_ERR_RADIO;
    }
    return SL_OK;
}

uint8_t sl_send_once(uint16_t dst, uint8_t type, const uint8_t *payload, uint8_t len)
{
    uint8_t n = sl_frame_build(rsp_frame, type, 0u, local_id, ++seq, payload, len);
    if (!n) {
        return SL_ERR_INVALID;
    }
    return radio_send(dst, rsp_frame, n);
}

static void handle_rx(const struct rf_pkt *p)
{
    if (!sl_frame_parse(p->data, p->len, &rx_info)) {
        sl_stats.rx_bad++;
        return;
    }
    rx_info.rssi = p->rssi;
    rx_info.dup  = 0u;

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

    default:
        sl_stats.rx_ok++;
        rx_info.dup = sl_dedupe(rx_info.src, rx_info.seq);
        if (rx_info.dup) {
            sl_stats.rx_dup++;
        }
        if (rx_info.type == SL_T_DATA) {
            /* ACK before application processes the payload (including duplicates) */
            (void)sl_reply(&rx_info, SL_T_ACK, 0, 0u);
            if (rx_info.dup) {
                break;
            }
        }
        if (on_rx) {
            on_rx(&rx_info);
        }
        break;
    }
}

void sl_poll(void)
{
    const struct rf_pkt *p = rf_rail_poll();
    if (p) {
        handle_rx(p);
    }

    if (state == ST_IDLE || (uint32_t)(pm_ms() - deadline_t0) < deadline_ms) {
        return;
    }
    if (state == ST_WAIT) {
        if (attempts >= SL_MAX_ATTEMPTS) {
            finish(SL_ERR_NORESPONSE, 0);
            return;
        }
        uint32_t ms = 5u + (uint32_t)(next_rand() % ((uint16_t)SL_BACKOFF_MS * attempts + 1u));
        state = ST_BACKOFF;
        arm(ms);
    } else {
        attempt();
    }
}
