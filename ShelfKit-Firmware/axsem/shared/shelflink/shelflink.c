/**
 * @file shelflink.c
 * @brief Acknowledged-message link layer, see shelflink.h
 */

#include <libmftypes.h>
#include <libmfwtimer.h>
#include "axradio.h"
#include "shelfhw.h"
#include "shelflink.h"
#include "sl_proto.h"

#define SL_RX_TRAILER 2

struct sl_stats __xdata sl_stats;
uint32_t __xdata sl_tx_frames;

enum {
    ST_IDLE,        /* no request in flight                              */
    ST_WAIT,        /* transmitted, waiting for the response             */
    ST_BACKOFF      /* no response, waiting to retry                     */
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
static struct wtimer_desc __xdata timer;
static sl_rx_handler on_rx;
static sl_done_handler on_done;
#ifdef SL_WINDOW
/* the window being received (see SL_T_WDATA in shelflink.h) */
static uint8_t __xdata win_valid;
static uint8_t __xdata win_id;
static uint8_t __xdata win_next;
static uint8_t __xdata win_ack[2];
static uint8_t __xdata win_w0;
static uint8_t __xdata win_deliver;
#endif

static void fill_addr(struct axradio_address __xdata *a, uint16_t dst)
{
    a->addr[0] = (uint8_t)dst;
    a->addr[1] = (uint8_t)(dst >> 8);
    a->addr[2] = net_id;
    a->addr[3] = 0;
    a->addr[4] = 0;
}

static uint8_t radio_send(uint16_t dst, const uint8_t __xdata *frame, uint8_t len)
{
    struct axradio_address __xdata a;

    fill_addr(&a, dst);
    if (axradio_transmit(&a, frame, len) != AXRADIO_ERR_NOERROR)
        return AXRADIO_ERR_BUSY;
    sl_tx_frames++;                 /* requests, retries and ACKs: all cost a transmitter burst */
    return AXRADIO_ERR_NOERROR;
}

static void arm_timer(uint16_t ticks)
{
    wtimer_remove(&timer);
    timer.time = ticks;
    wtimer0_addrelative(&timer);
}

static struct sl_done __xdata done_info;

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

/* Starts one transmission of the pending request and opens the response window. */
static void attempt(void)
{
    uint8_t r;

    attempts++;
    if (attempts > 1)
        req_frame[1] |= SL_F_RETRY;
    sl_stats.tx_att++;
    r = radio_send(req_dst, req_frame, req_len);
    if (r != AXRADIO_ERR_NOERROR)
        sl_stats.tx_err++;
    /* A refused transmission just burns the window and is retried like a lost one */
    state = ST_WAIT;
    arm_timer(SHELFHW_MS_TO_TICKS(SL_RSP_TIMEOUT_MS));
}

static void timer_cb(struct wtimer_desc __xdata *desc)
{
    uint16_t ms;

    (void)desc;
    if (state == ST_WAIT) {
        if (attempts >= SL_MAX_ATTEMPTS) {
            finish(SL_ERR_NORESPONSE, 0);
            return;
        }
        ms = 5 + (uint16_t)(shelfhw_random() % ((uint16_t)SL_BACKOFF_MS * attempts + 1));
        state = ST_BACKOFF;
        arm_timer(SHELFHW_MS_TO_TICKS(ms));
    } else if (state == ST_BACKOFF) {
        attempt();
    }
}

uint8_t sl_init(uint16_t id, uint8_t net, sl_rx_handler rx_handler, sl_done_handler done_handler)
{
    struct axradio_address_mask __xdata local;
    uint8_t r;

    node_id = id;
    net_id = net;
    on_rx = rx_handler;
    on_done = done_handler;
    state = ST_IDLE;
    seq = (uint8_t)shelfhw_random();
    timer.handler = timer_cb;
    sl_dedupe_reset();

    r = axradio_init();
    if (r != AXRADIO_ERR_NOERROR)
        return r;

    fill_addr((struct axradio_address __xdata *)&local, id);
    local.mask[0] = 0xFF;
    local.mask[1] = 0xFF;
    local.mask[2] = 0xFF;
    local.mask[3] = 0x00;
    local.mask[4] = 0x00;
    axradio_set_local_address(&local);

    r = axradio_set_mode(AXRADIO_MODE_ASYNC_RECEIVE);
    axradio_setup_pincfg2();
    return r;
}

static struct axradio_address_mask __xdata local_addr;

uint8_t sl_set_local(uint16_t id, uint8_t net)
{
    struct axradio_address_mask *local = &local_addr;

    node_id = id;
    net_id = net;
    fill_addr((struct axradio_address __xdata *)local, id);
    local->mask[0] = 0xFF;
    local->mask[1] = 0xFF;
    local->mask[2] = 0xFF;
    local->mask[3] = 0x00;
    local->mask[4] = 0x00;
    axradio_set_local_address(local);
    return 0;
}

uint16_t sl_local(void)
{
    return node_id;
}

uint8_t sl_busy(void)
{
    return state != ST_IDLE;
}

uint8_t sl_send(uint16_t dst, uint8_t type, const uint8_t __xdata *payload, uint8_t len)
{
    if (state != ST_IDLE)
        return SL_ERR_BUSY;
#ifdef SL_SEND_ONCE
    if (type != SL_T_POLL && type != SL_T_DATA && type != SL_T_WDATA)
#else
    if (type != SL_T_POLL && type != SL_T_DATA)
#endif
        return SL_ERR_INVALID;
    req_len = sl_frame_build(req_frame, type, 0, node_id, (uint8_t)(seq + 1), payload, len);
    if (!req_len)
        return SL_ERR_INVALID;
#ifdef SL_SEND_ONCE
    if (type == SL_T_WDATA) {
        /* Last frame of a window: if the previous unacked frame is still on air,
         * tell batch_step() to retry next turn instead of burning attempt 1. */
        if (radio_send(dst, req_frame, req_len) != AXRADIO_ERR_NOERROR)
            return SL_ERR_BUSY;
        seq++;
        req_dst = dst;
        attempts = 1;
        sl_stats.tx_req++;
        sl_stats.tx_att++;
        state = ST_WAIT;
        arm_timer(SHELFHW_MS_TO_TICKS(SL_RSP_TIMEOUT_MS));
        return SL_OK;
    }
#endif
    seq++;
    req_dst = dst;
    attempts = 0;
    sl_stats.tx_req++;
    attempt();
    return SL_OK;
}

#ifdef SL_SEND_ONCE    /* hub only: its parameters would cost the tag internal RAM it lacks */
uint8_t sl_send_once(uint16_t dst, uint8_t type, const uint8_t __xdata *payload, uint8_t len)
{
    uint8_t n;

    if (state != ST_IDLE)
        return SL_ERR_BUSY;         /* req_frame belongs to the request in flight */
    n = sl_frame_build(req_frame, type, 0, node_id, (uint8_t)(seq + 1), payload, len);
    if (!n)
        return SL_ERR_INVALID;
    /* the engine copies the frame into its own buffer, so req_frame is free again at once;
     * it refuses while the previous frame is still going out */
    if (radio_send(dst, req_frame, n) != AXRADIO_ERR_NOERROR)
        return SL_ERR_BUSY;
    seq++;
    sl_stats.tx_att++;
    return SL_OK;
}
#endif

uint8_t sl_reply(const struct sl_rx __xdata *to, uint8_t type, const uint8_t __xdata *payload, uint8_t len)
{
    uint8_t n = sl_frame_build(rsp_frame, type, 0, node_id, to->seq, payload, len);

    if (!n)
        return SL_ERR_INVALID;
    if (radio_send(to->src, rsp_frame, n) != AXRADIO_ERR_NOERROR) {
        sl_stats.tx_err++;
        return SL_ERR_RADIO;
    }
    return SL_OK;
}

static void handle_rx(struct axradio_status __xdata *st)
{
    /* the radio delivers the 2-byte hardware CRC after the frame */
    uint8_t flen = (uint8_t)st->u.rx.pktlen;

    if (flen >= SL_RX_TRAILER)
        flen -= SL_RX_TRAILER;
    if (!sl_frame_parse(st->u.rx.pktdata, flen, &rx_info)) {
        static uint8_t __xdata dbg_bad;
        sl_stats.rx_bad++;
        if (st->u.rx.pktlen > 9 && dbg_bad < 6) {
            dbg_bad++;
            log_puts("badfrm len=");
            log_dec(st->u.rx.pktlen);
            log_puts(" b0=");
            log_hex8(st->u.rx.pktdata[0]);
            log_puts(" b4=");
            log_hex8(st->u.rx.pktdata[4]);
            log_nl();
        }
        return;
    }
    rx_info.rssi = st->u.rx.phy.rssi;
    rx_info.dup = 0;

    switch (rx_info.type) {
    case SL_T_POLL_RSP:
    case SL_T_ACK:
        if (state != ST_IDLE && rx_info.src == req_dst && rx_info.seq == seq) {
            wtimer_remove(&timer);
            sl_stats.rx_ok++;
            finish(SL_OK, &rx_info);
        } else {
            sl_stats.rx_stray++;
        }
        break;

#ifdef SL_WINDOW
    case SL_T_WDATA:
        sl_stats.rx_ok++;
        if (rx_info.len < SL_W_HDR) {
            sl_stats.rx_bad++;
            break;
        }
        rx_info.dup = sl_dedupe(rx_info.src, rx_info.seq);
        if (rx_info.dup)
            sl_stats.rx_dup++;
        win_w0 = rx_info.payload[0];
        if (!(win_w0 & SL_W_ANY) && (!win_valid || rx_info.payload[1] != win_id)) {
            win_valid = 1;          /* a new window: count from its first frame */
            win_id = rx_info.payload[1];
            win_next = 0;
        }
        win_deliver = (uint8_t)(!rx_info.dup
            && ((win_w0 & SL_W_ANY) || (win_w0 & SL_W_IDX) == win_next));
        if (win_deliver && !(win_w0 & SL_W_ANY))
            win_next++;
        if (win_w0 & SL_W_ACK) {
            /* Answer BEFORE calling on_rx(), matching SL_T_DATA: OP_ZEND runs
             * eco_decode() (~0.5 s) and OP_FW_CHUNK writes flash, which would
             * otherwise miss the hub's 60 ms ACK window and force whole-window retries. */
            win_ack[0] = win_id;
            win_ack[1] = win_next;
            sl_reply(&rx_info, SL_T_ACK, win_ack, 2);
        }
        if (win_deliver && on_rx) {
            rx_info.type = SL_T_DATA;   /* the application sees the inner DATA */
            rx_info.payload += SL_W_HDR;
            rx_info.len -= SL_W_HDR;
            on_rx(&rx_info);
        }
        break;
#endif

    default:    /* POLL, DATA */
        sl_stats.rx_ok++;
        rx_info.dup = sl_dedupe(rx_info.src, rx_info.seq);
        if (rx_info.dup)
            sl_stats.rx_dup++;
        if (rx_info.type == SL_T_DATA) {
            /* Answered before the application sees it, duplicates included */
            sl_reply(&rx_info, SL_T_ACK, 0, 0);
            if (rx_info.dup)
                break;
        }
        if (on_rx)
            on_rx(&rx_info);
        break;
    }
}

/* Event sink the engine calls from the wtimer callback context */
void axradio_statuschange(struct axradio_status __xdata *st)
{
    if (st->status == AXRADIO_STAT_RECEIVE && st->error == AXRADIO_ERR_NOERROR)
        handle_rx(st);
}
