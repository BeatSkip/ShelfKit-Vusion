/**
 * @file ble_radio.c
 * @brief BLE link layer timing on the EFR32FG22 radio, through RAIL's BLE PHY
 *
 * Silicon Labs sells the FG22 for proprietary and 802.15.4 use and has no Bluetooth stack
 * for it, but the RAIL library for this die carries the BLE PHY without a part check. RAIL does
 * the packets (preamble, access address, whitening, CRC) and the 150 us turnarounds; this file
 * does the timing; common/ble/ble_ll.c does the protocol.
 *
 * Everything after ble_radio_start() runs in RAIL's event callback (interrupt context):
 *
 *   advertising   TX ADV_IND -> RX (150 us) -> SCAN_REQ: automatic TX of the preloaded
 *                 SCAN_RSP; CONNECT_IND: connected; silence: next channel
 *   connection    scheduled RX around the anchor -> good packet: automatic TX 150 us later
 *                 (the FIFO is filled in the callback, inside that gap) -> RX again for
 *                 more data -> silence: event over, schedule the next one
 *
 * A packet with a bad CRC ends the event without an answer; the phone repeats it.
 */
#include "ble_radio.h"
#include "ble_ll.h"
#include "rf_rail.h"
#include "rail.h"
#include "rail_ble.h"
#include "pm.h"
#include <string.h>

#ifdef __arm__
#define IRQ_OFF()       __asm volatile ("cpsid i" ::: "memory")
#define IRQ_ON()        __asm volatile ("cpsie i" ::: "memory")
#else                                           /* tests/ on a PC */
#define IRQ_OFF()
#define IRQ_ON()
#endif

#define T_IFS_US        150u
#define SYNC_US         40u                     /* preamble + access address at 1 Mbit/s */
#define OWN_PPM         50u
#define WIDEN_BASE_US   32u                     /* 16 us jitter on each side */
#define RX_EARLY_US     60u                     /* let the receiver settle before the window */
#define SCHED_MIN_US    250u                    /* least lead time for a scheduled receive */

#define EV_TX_FAIL  (RAIL_EVENT_TX_ABORTED | RAIL_EVENT_TX_BLOCKED | RAIL_EVENT_TX_UNDERFLOW \
                     | RAIL_EVENT_TX_CHANNEL_BUSY)
#define EV_RX_END   (RAIL_EVENT_RX_TIMEOUT | RAIL_EVENT_RX_SCHEDULED_RX_END \
                     | RAIL_EVENT_RX_SCHEDULED_RX_MISSED | RAIL_EVENT_RX_FRAME_ERROR \
                     | RAIL_EVENT_RX_FIFO_OVERFLOW | RAIL_EVENT_RX_PACKET_ABORTED)

volatile struct ble_diag ble_diag;

static RAIL_Handle_t rh;
static const struct ble_adv *gap;

enum { R_OFF, R_IDLE, R_ADV, R_CONN };
static volatile uint8_t mode;

static uint8_t adv_ch;                          /* 37..39 */
static uint8_t adv_pdu[LL_ADV_MAX], rsp_pdu[LL_ADV_MAX];
static volatile uint8_t adv_over;

static uint32_t anchor;                         /* expected start of this event, us */
static uint32_t last_sync;                      /* start of the last packet we heard in time */
static uint32_t win_open, win_close;            /* the scheduled receive window */
static uint32_t last_good;                      /* for the supervision timeout */
static uint8_t  heard;                          /* a packet arrived in this event */
static uint8_t  established;

/* ── advertising ────────────────────────────────────────────────────────── */

static void adv_next(void)
{
    if (adv_ch > 39u) {
        mode = R_IDLE;
        adv_over = 1u;
        return;
    }
    (void)RAIL_BLE_ConfigChannelRadioParams(rh, LL_ADV_CRC, LL_ADV_AA, adv_ch, false);
    uint16_t n = (uint16_t)(2u + adv_pdu[1]);
    (void)RAIL_WriteTxFifo(rh, adv_pdu, n, true);
    if (RAIL_StartTx(rh, ll_rf_channel(adv_ch), RAIL_TX_OPTIONS_DEFAULT, NULL) != RAIL_STATUS_NO_ERROR) {
        ble_diag.tx_err++;
        mode = R_IDLE;
        adv_over = 1u;
    }
}

static void adv_advance(void)
{
    RAIL_Idle(rh, RAIL_IDLE_ABORT, true);
    adv_ch++;
    adv_next();
}

/* ── connection events ──────────────────────────────────────────────────── */

static void conn_end(uint8_t reason)
{
    RAIL_Idle(rh, RAIL_IDLE_ABORT, true);
    ble_diag.last_end = reason;
    ll.end_reason = reason;
    mode = R_IDLE;
}

/* Opens the receiver for the event at `anchor`. False: that moment has passed. */
static bool conn_listen(void)
{
    uint32_t drift = (uint32_t)(((uint64_t)(anchor - last_sync) * (ll.sca_ppm + OWN_PPM)) / 1000000u)
                   + WIDEN_BASE_US;
    uint32_t window = (uint32_t)ll.win_size * 1250u;
    uint8_t ch = ll_next_channel();             /* once per event, heard or not */

    win_open  = anchor - drift - RX_EARLY_US;
    win_close = anchor + window + drift + SYNC_US + 100u;
    if ((int32_t)(win_open - RAIL_GetTime()) < (int32_t)SCHED_MIN_US) {
        return false;
    }
    (void)RAIL_BLE_ConfigChannelRadioParams(rh, ll.crc_init, ll.aa, ch, false);
    RAIL_ScheduleRxConfig_t cfg = {
        .start = win_open,  .startMode = RAIL_TIME_ABSOLUTE,
        .end   = win_close, .endMode   = RAIL_TIME_ABSOLUTE,
        .rxTransitionEndSchedule = 1u,          /* after the first packet: plain RX with a timeout */
        .hardWindowEnd = 0u,
    };
    heard = 0u;
    return RAIL_ScheduleRx(rh, ll_rf_channel(ch), &cfg, NULL) == RAIL_STATUS_NO_ERROR;
}

static void conn_next(void)
{
    RAIL_Idle(rh, RAIL_IDLE_ABORT, true);
    ble_diag.conn_events++;
    if (heard) {
        ll.win_size = 0u;                       /* the phone's anchor is known now */
    } else {
        ble_diag.missed++;
    }
    for (;;) {
        if (ll.end_after_tx) {
            conn_end(ll.end_after_tx);
            return;
        }
        if (ll.end_reason) {
            conn_end(ll.end_reason);
            return;
        }
        uint32_t quiet = RAIL_GetTime() - last_good;
        uint32_t limit = established ? (uint32_t)ll.timeout * 10000u : (uint32_t)ll.interval * 1250u * 6u + 50000u;
        if (quiet > limit) {
            conn_end(established ? LL_END_TIMEOUT : LL_END_NOT_ESTAB);
            return;
        }
        uint32_t step = (uint32_t)ll.interval * 1250u;      /* the interval before any update */
        anchor += step;
        if (ll_next_event()) {
            anchor += (uint32_t)ll.win_offset * 1250u;
        }
        if (conn_listen()) {
            return;
        }
        ble_diag.late++;
    }
}

static void conn_start(uint32_t packet_start)
{
    /* CONNECT_IND: preamble, access address, 36 bytes and CRC = 352 us on air */
    uint32_t end = packet_start + 352u;
    anchor      = end + 1250u + (uint32_t)ll.win_offset * 1250u;
    last_sync   = end;
    last_good   = end;
    established = 0u;
    mode = R_CONN;
    ble_diag.connects++;
    if (!conn_listen()) {
        ble_diag.late++;
        conn_next();
    }
}

/* ── RAIL events ────────────────────────────────────────────────────────── */

static void on_packet(void)
{
    RAIL_RxPacketInfo_t info;
    uint8_t pdu[LL_ADV_MAX];
    RAIL_RxPacketHandle_t ph = RAIL_GetRxPacketInfo(rh, RAIL_RX_PACKET_HANDLE_NEWEST, &info);

    if (ph == RAIL_RX_PACKET_HANDLE_INVALID || info.packetBytes < 2u || info.packetBytes > sizeof(pdu)) {
        if (ph != RAIL_RX_PACKET_HANDLE_INVALID) {
            (void)RAIL_ReleaseRxPacket(rh, ph);
        }
        if (mode == R_ADV) adv_advance(); else conn_next();
        return;
    }
    uint8_t len = (uint8_t)info.packetBytes;
    RAIL_CopyRxPacket(pdu, &info);

    bool connect = false;
    if (mode == R_ADV) {
        bool mine = len >= 14u && memcmp(&pdu[8], gap->addr, 6) == 0 && (pdu[0] & 0x80u);
        uint8_t type = pdu[0] & 0x0Fu;
        if (mine && type == LL_SCAN_REQ && (pdu[1] & 0x3Fu) == 12u) {
            ble_diag.scan_reqs++;               /* the preloaded SCAN_RSP leaves by itself */
        } else {
            RAIL_Idle(rh, RAIL_IDLE_ABORT, true);       /* stop the automatic answer */
            connect = mine && type == LL_CONNECT_IND && ll_connect(pdu, len);
        }
    } else {
        /* First the answer, the radio sends it 150 us after the packet. */
        uint8_t reply[LL_PDU_MAX];
        ll_rx(pdu, len);
        uint8_t n = ll_tx(reply);
        (void)RAIL_WriteTxFifo(rh, reply, n, true);
        ble_diag.rx++;
    }

    uint32_t start = RAIL_GetTime() - 8u * (len + 8u);      /* close enough if RAIL has no stamp */
    if (connect || (mode == R_CONN && !heard)) {
        RAIL_RxPacketDetails_t det;
        memset(&det, 0, sizeof(det));
        det.timeReceived.timePosition     = RAIL_PACKET_TIME_DEFAULT;
        det.timeReceived.totalPacketBytes = (uint16_t)(len + 3u);       /* with the CRC */
        if (RAIL_GetRxPacketDetailsAlt(rh, ph, &det) == RAIL_STATUS_NO_ERROR) {
            det.timeReceived.totalPacketBytes = (uint16_t)(len + 3u);
            if (RAIL_GetRxTimePreambleStartAlt(rh, &det) == RAIL_STATUS_NO_ERROR) {
                start = det.timeReceived.packetTime;
            }
        }
    }
    (void)RAIL_ReleaseRxPacket(rh, ph);

    if (connect) {
        conn_start(start);
    } else if (mode == R_CONN) {
        if (!heard) {
            anchor = start;
            last_sync = start;
            heard = 1u;
        }
        last_good   = RAIL_GetTime();
        established = 1u;
    } else if (mode == R_ADV && RAIL_GetRadioState(rh) == RAIL_RF_STATE_IDLE) {
        adv_advance();                          /* somebody else's packet */
    }
}

/* Called from rf_rail.c's event callback while BLE owns the radio. */
void ble_radio_event(RAIL_Handle_t handle, RAIL_Events_t ev)
{
    (void)handle;
    if (mode != R_ADV && mode != R_CONN) {
        return;
    }
    if (ev & RAIL_EVENT_RX_PACKET_RECEIVED) {
        on_packet();
        return;
    }
    if (ev & RAIL_EVENT_TX_PACKET_SENT) {
        ble_diag.tx++;
        if (mode == R_ADV) {
            (void)RAIL_WriteTxFifo(rh, rsp_pdu, (uint16_t)(2u + rsp_pdu[1]), true);
        } else if (ll.end_after_tx || ll.end_reason) {
            conn_next();                        /* said goodbye: nothing more to hear */
            return;
        }
        /* no return: the receive timeout may come in the same call */
    }
    if (ev & EV_TX_FAIL) {
        ble_diag.tx_err++;
        if (mode == R_ADV) adv_advance(); else conn_next();
        return;
    }
    if (ev & EV_RX_END) {
        if (ev & RAIL_EVENT_RX_FRAME_ERROR) {
            ble_diag.crc_err++;
        }
        if (mode == R_ADV) {
            adv_advance();
        } else if ((int32_t)(RAIL_GetTime() - win_open) >= 0 || (ev & RAIL_EVENT_RX_SCHEDULED_RX_MISSED)) {
            conn_next();                        /* else: a late echo of the previous event */
        }
    }
}

/* ── main loop side ─────────────────────────────────────────────────────── */

uint8_t ble_radio_start(const struct ble_adv *adv)
{
    gap  = adv;
    mode = R_OFF;

    adv_pdu[0] = LL_ADV_IND  | 0x40u;           /* TxAdd: our address is random */
    adv_pdu[1] = (uint8_t)(6u + adv->adv_len);
    memcpy(&adv_pdu[2], adv->addr, 6);
    memcpy(&adv_pdu[8], adv->adv, adv->adv_len);
    rsp_pdu[0] = LL_SCAN_RSP | 0x40u;
    rsp_pdu[1] = (uint8_t)(6u + adv->rsp_len);
    memcpy(&rsp_pdu[2], adv->addr, 6);
    memcpy(&rsp_pdu[8], adv->rsp, adv->rsp_len);

    rh = rf_rail_borrow();
    if (rh == NULL) {
        return ble_diag.start_err = 1u;
    }
    RAIL_BLE_Init(rh);
    if (RAIL_BLE_ConfigPhy1MbpsViterbi(rh) != RAIL_STATUS_NO_ERROR) {
        return ble_diag.start_err = 2u;
    }
    if (rf_rail_power() != 0u) {                /* the PA settings belong to the PHY */
        return ble_diag.start_err = 3u;
    }
    RAIL_StateTiming_t t = {
        .idleToRx = 100u, .idleToTx = 100u,
        .txToRx = T_IFS_US - 10u,               /* listen a little early */
        .rxToTx = T_IFS_US,
        .rxSearchTimeout = 0u,
        .txToRxSearchTimeout = 10u + SYNC_US + 60u,
        .txToTx = 0u,
    };
    RAIL_StateTransitions_t rx = { .success = RAIL_RF_STATE_TX, .error = RAIL_RF_STATE_IDLE };
    RAIL_StateTransitions_t tx = { .success = RAIL_RF_STATE_RX, .error = RAIL_RF_STATE_IDLE };
    if (RAIL_SetStateTiming(rh, &t) != RAIL_STATUS_NO_ERROR
        || RAIL_SetRxTransitions(rh, &rx) != RAIL_STATUS_NO_ERROR
        || RAIL_SetTxTransitions(rh, &tx) != RAIL_STATUS_NO_ERROR) {
        return ble_diag.start_err = 4u;
    }
    if (RAIL_ConfigEvents(rh, RAIL_EVENTS_ALL, RAIL_EVENT_RX_PACKET_RECEIVED | RAIL_EVENT_TX_PACKET_SENT
                                               | EV_TX_FAIL | EV_RX_END) != RAIL_STATUS_NO_ERROR) {
        return ble_diag.start_err = 5u;
    }
    mode = R_IDLE;
    return ble_diag.start_err = 0u;
}

void ble_radio_stop(void)
{
    mode = R_OFF;
    if (rh != NULL) {
        RAIL_Idle(rh, RAIL_IDLE_FORCE_SHUTDOWN_CLEAR_FLAGS, true);
        RAIL_BLE_Deinit(rh);
        (void)rf_rail_give_back();
        rh = NULL;
    }
}

bool ble_radio_advertise(void)
{
    if (mode != R_IDLE) {
        return mode == R_CONN;
    }
    ble_diag.adv_events++;
    adv_over = 0u;
    adv_ch   = 37u;
    uint32_t t0 = pm_ms();
    mode = R_ADV;
    adv_next();
    while (mode == R_ADV && !adv_over) {
        if ((uint32_t)(pm_ms() - t0) > 30u) {   /* RAIL never reported back */
            mode = R_IDLE;
            break;
        }
    }
    if (mode != R_CONN) {
        RAIL_Idle(rh, RAIL_IDLE_FORCE_SHUTDOWN_CLEAR_FLAGS, true);
    }
    return mode == R_CONN;
}

bool ble_radio_connected(void)
{
    return mode == R_CONN;
}

void ble_radio_tick(void)
{
    if (mode != R_CONN) {
        return;
    }
    IRQ_OFF();
    uint32_t stuck = 20000u + (uint32_t)ll.interval * 1250u;
    if (mode == R_CONN && (int32_t)(RAIL_GetTime() - win_close) > (int32_t)stuck && !ll.end_reason) {
        conn_end(LL_END_TIMEOUT);
    }
    IRQ_ON();
}
