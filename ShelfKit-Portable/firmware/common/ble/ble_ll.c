/**
 * @file ble_ll.c
 * @brief Minimal Bluetooth LE link layer, peripheral role (see ble_ll.h)
 */
#include "ble_ll.h"
#include <string.h>

enum {
    CONNECTION_UPDATE_IND = 0x00, CHANNEL_MAP_IND = 0x01, TERMINATE_IND = 0x02, ENC_REQ = 0x03,
    UNKNOWN_RSP = 0x07, FEATURE_REQ = 0x08, FEATURE_RSP = 0x09, VERSION_IND = 0x0C,
    REJECT_IND = 0x0D, PING_REQ = 0x12, PING_RSP = 0x13
};

struct ll_conn ll;

/* One producer and one consumer each, so free-running indexes are enough. */
static struct ll_pdu rx_ring[LL_RX_RING], tx_ring[LL_TX_RING], ctrl_ring[LL_CTRL_RING];
static volatile uint8_t rx_w, rx_r, tx_w, tx_r, ctrl_w, ctrl_r;

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

#define BARRIER() __asm volatile ("" ::: "memory")

/* ── connection set-up ──────────────────────────────────────────────────── */

static uint8_t count_channels(const uint8_t chm[5])
{
    uint8_t n = 0;
    for (uint8_t c = 0; c < 37u; c++) {
        n = (uint8_t)(n + ((chm[c >> 3] >> (c & 7u)) & 1u));
    }
    return n;
}

static bool timing_ok(uint8_t win_size, uint16_t interval, uint16_t timeout)
{
    return interval >= 6u && interval <= 3200u && win_size >= 1u && win_size <= interval
        && timeout >= 10u && timeout <= 3200u;
}

bool ll_connect(const uint8_t *pdu, uint8_t len)
{
    static const uint16_t sca[8] = { 500, 250, 150, 100, 75, 50, 30, 20 };

    if (len < 36u || (pdu[0] & 0x0Fu) != LL_CONNECT_IND || (pdu[1] & 0x3Fu) != 34u) {
        return false;
    }
    const uint8_t *d = &pdu[14];                /* after the header, InitA and AdvA */
    if (!timing_ok(d[7], le16(&d[10]), le16(&d[14])) || count_channels(&d[16]) < 2u) {
        return false;
    }
    uint8_t hop = d[21] & 0x1Fu;
    if (hop < 5u || hop > 16u) {
        return false;
    }

    memset(&ll, 0, sizeof(ll));
    rx_w = rx_r = tx_w = tx_r = ctrl_w = ctrl_r = 0u;
    ll.aa         = (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
    ll.crc_init   = (uint32_t)d[4] | ((uint32_t)d[5] << 8) | ((uint32_t)d[6] << 16);
    ll.win_size   = d[7];
    ll.win_offset = le16(&d[8]);
    ll.interval   = le16(&d[10]);
    ll.latency    = le16(&d[12]);
    ll.timeout    = le16(&d[14]);
    memcpy(ll.chm, &d[16], 5);
    ll.hop        = hop;
    ll.sca_ppm    = sca[d[21] >> 5];
    return true;
}

/* ── channels and events ────────────────────────────────────────────────── */

uint8_t ll_next_channel(void)
{
    ll.unmapped = (uint8_t)((ll.unmapped + ll.hop) % 37u);
    if ((ll.chm[ll.unmapped >> 3] >> (ll.unmapped & 7u)) & 1u) {
        return ll.unmapped;
    }
    uint8_t want = (uint8_t)(ll.unmapped % count_channels(ll.chm));
    for (uint8_t c = 0; c < 37u; c++) {
        if ((ll.chm[c >> 3] >> (c & 7u)) & 1u) {
            if (want == 0u) {
                return c;
            }
            want--;
        }
    }
    return 0u;
}

bool ll_next_event(void)
{
    bool update = false;
    ll.event++;
    if (ll.chm_pending && ll.event == ll.chm_instant) {
        ll.chm_pending = 0u;
        memcpy(ll.chm, ll.chm_new, 5);
    }
    if (ll.upd_pending && ll.event == ll.upd_instant) {
        ll.upd_pending = 0u;
        ll.win_size   = ll.upd[0];
        ll.win_offset = le16(&ll.upd[1]);
        ll.interval   = le16(&ll.upd[3]);
        ll.latency    = le16(&ll.upd[5]);
        ll.timeout    = le16(&ll.upd[7]);
        update = true;
    }
    return update;
}

uint8_t ll_rf_channel(uint8_t ch)
{
    if (ch == 37u) return 0u;
    if (ch == 38u) return 12u;
    if (ch == 39u) return 39u;
    return (uint8_t)(ch < 11u ? ch + 1u : ch + 2u);
}

/* ── control PDUs ───────────────────────────────────────────────────────── */

static bool ctrl_push(const uint8_t *d, uint8_t len)
{
    if ((uint8_t)(ctrl_w - ctrl_r) >= LL_CTRL_RING) {
        return false;
    }
    struct ll_pdu *p = &ctrl_ring[ctrl_w % LL_CTRL_RING];
    p->llid = LL_ID_CTRL;
    p->len  = len;
    memcpy(p->data, d, len);
    BARRIER();
    ctrl_w++;
    return true;
}

/* False: no room for the answer, so leave the PDU unacknowledged and get it again. */
static bool ctrl_rx(const uint8_t *d, uint8_t len)
{
    uint8_t r[9] = { 0 };

    if (len == 0u) {
        return true;
    }
    switch (d[0]) {
    case CONNECTION_UPDATE_IND:
        if (len < 12u) {
            return true;
        }
        ll.upd_instant = le16(&d[10]);
        if (!timing_ok(d[1], le16(&d[4]), le16(&d[8]))
            || (uint16_t)(ll.upd_instant - ll.event - 1u) >= 32766u) {
            ll.end_reason = LL_END_INSTANT;     /* we can no longer follow the phone */
            return true;
        }
        memcpy(ll.upd, &d[1], 9);
        ll.upd_pending = 1u;
        return true;

    case CHANNEL_MAP_IND:
        if (len < 8u || count_channels(&d[1]) < 2u) {
            return true;
        }
        ll.chm_instant = le16(&d[6]);
        if ((uint16_t)(ll.chm_instant - ll.event) >= 32767u) {
            ll.end_reason = LL_END_INSTANT;
            return true;
        }
        memcpy(ll.chm_new, &d[1], 5);
        if (ll.chm_instant == ll.event) {
            memcpy(ll.chm, ll.chm_new, 5);
        } else {
            ll.chm_pending = 1u;
        }
        return true;

    case TERMINATE_IND:
        ll.end_after_tx = (uint8_t)(len > 1u && d[1] ? d[1] : 0x13u);
        return true;

    case FEATURE_REQ:
        r[0] = FEATURE_RSP;                     /* no optional features at all */
        return ctrl_push(r, 9);

    case VERSION_IND:
        if (ll.version_sent) {
            return true;
        }
        r[0] = VERSION_IND;
        r[1] = 0x08u;                           /* Bluetooth 4.2 */
        r[2] = 0xFFu; r[3] = 0xFFu;             /* no company id */
        r[4] = 0x01u;
        if (!ctrl_push(r, 6)) {
            return false;
        }
        ll.version_sent = 1u;
        return true;

    case PING_REQ:
        r[0] = PING_RSP;
        return ctrl_push(r, 1);

    case ENC_REQ:
        r[0] = REJECT_IND;
        r[1] = 0x1Au;                           /* unsupported remote feature */
        return ctrl_push(r, 2);

    case UNKNOWN_RSP:
    case FEATURE_RSP:
    case REJECT_IND:
    case PING_RSP:
        return true;                            /* answers: never answer an answer */

    default:
        r[0] = UNKNOWN_RSP;
        r[1] = d[0];
        return ctrl_push(r, 2);
    }
}

/* ── data PDUs ──────────────────────────────────────────────────────────── */

void ll_rx(const uint8_t *pdu, uint8_t len)
{
    if (len < 2u) {
        return;
    }
    uint8_t h = pdu[0], n = pdu[1];

    /* did the phone get our last PDU? */
    if (ll.inflight_valid && ((h >> 2) & 1u) != ll.sn) {
        ll.sn ^= 1u;
        ll.inflight_valid = 0u;
        if (ll.inflight.llid == LL_ID_CTRL && ll.inflight.data[0] == TERMINATE_IND) {
            ll.end_reason = LL_END_LOCAL;
        }
    }

    /* something new from the phone? Without room for it, keep NESN: it sends it again. */
    if (((h >> 3) & 1u) != ll.nesn) {
        return;
    }
    if (n > LL_PDU_DATA || n > (uint8_t)(len - 2u)) {
        return;
    }
    if ((h & 3u) == LL_ID_CTRL) {
        if (!ctrl_rx(&pdu[2], n)) {
            return;
        }
    } else if (n > 0u) {
        if ((uint8_t)(rx_w - rx_r) >= LL_RX_RING) {
            return;
        }
        struct ll_pdu *p = &rx_ring[rx_w % LL_RX_RING];
        p->llid = h & 3u;
        p->len  = n;
        memcpy(p->data, &pdu[2], n);
        BARRIER();
        rx_w++;
    }
    ll.nesn ^= 1u;
}

uint8_t ll_tx(uint8_t out[LL_PDU_MAX])
{
    if (!ll.inflight_valid) {
        if (ctrl_w != ctrl_r) {
            ll.inflight = ctrl_ring[ctrl_r % LL_CTRL_RING];
            BARRIER();
            ctrl_r++;
        } else if (tx_w != tx_r) {
            ll.inflight = tx_ring[tx_r % LL_TX_RING];
            BARRIER();
            tx_r++;
        } else {
            ll.inflight.llid = LL_ID_CONT;
            ll.inflight.len  = 0u;
        }
        ll.inflight_valid = 1u;
    }
    uint8_t more = (ctrl_w != ctrl_r || tx_w != tx_r) ? 1u : 0u;
    out[0] = (uint8_t)(ll.inflight.llid | (ll.nesn << 2) | (ll.sn << 3) | (more << 4));
    out[1] = ll.inflight.len;
    memcpy(&out[2], ll.inflight.data, ll.inflight.len);
    return (uint8_t)(2u + ll.inflight.len);
}

void ll_terminate(void)
{
    uint8_t d[2] = { TERMINATE_IND, 0x13u };
    if (!ll.term_queued && ctrl_push(d, 2)) {
        ll.term_queued = 1u;
    }
}

bool ll_rx_pop(struct ll_pdu *out)
{
    if (rx_w == rx_r) {
        return false;
    }
    *out = rx_ring[rx_r % LL_RX_RING];
    BARRIER();
    rx_r++;
    return true;
}

uint8_t ll_tx_space(void)
{
    return (uint8_t)(LL_TX_RING - (uint8_t)(tx_w - tx_r));
}

bool ll_tx_push(uint8_t llid, const uint8_t *data, uint8_t len)
{
    if (ll_tx_space() == 0u || len > LL_PDU_DATA) {
        return false;
    }
    struct ll_pdu *p = &tx_ring[tx_w % LL_TX_RING];
    p->llid = llid;
    p->len  = len;
    memcpy(p->data, data, len);
    BARRIER();
    tx_w++;
    return true;
}

bool ll_tx_idle(void)
{
    return tx_w == tx_r;
}
