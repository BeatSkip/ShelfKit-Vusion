/**
 * @file test_ble.c
 * @brief The tag's Bluetooth code against a simulated radio and a simulated phone, on a PC
 *
 *   python ShelfKit-Portable/firmware/tests/run.py
 *
 * ble_radio.c, ble_ll.c and ble_gatt.c are the real ones. The fake RAIL below keeps time in
 * microseconds, only lets the tag hear a packet when its receiver is open on the right channel
 * with the right access address, and starts the automatic answer 150 us after the packet. The
 * phone has its own channel hopping, acknowledgement and L2CAP code. What this cannot show is
 * whether the real chip's radio behaves like the fake one.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ble_ll.h"
#include "ble_gatt.h"
#include "ble_radio.h"
#include "rf_rail.h"
#include "rail.h"
#include "rail_ble.h"

#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); \
                           printf("\n"); exit(1); } } while (0)
#define ISR_US 45u                              /* interrupt latency + copying the packet */

/* ── fake radio ─────────────────────────────────────────────────────────── */

static uint32_t now;                            /* 32-bit us, wraps like RAIL's */
static int cmp(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0 ? -1 : a != b; }

enum { S_IDLE, S_TX, S_RX };
static int      st;
static uint32_t tx_start, tx_end, rx_on, rx_off;
static bool     rx_sched;
static uint8_t  rf_ch, fifo[256];
static uint16_t fifo_len;
static uint32_t cfg_aa, cfg_crc, air_aa, air_crc;
static uint16_t cfg_ch;
static RAIL_StateTiming_t timing;

struct air { bool on; uint32_t start, end, aa, crc; uint8_t ch, len, pdu[40]; bool corrupt; };
static struct air ph;                           /* the phone's next packet */
static struct air *rx_pkt;

RAIL_Handle_t rf_rail_borrow(void) { st = S_IDLE; return (RAIL_Handle_t)&st; }
uint8_t rf_rail_give_back(void) { return 0; }
uint8_t rf_rail_power(void) { return 0; }
void RAIL_BLE_Init(RAIL_Handle_t h) { (void)h; }
void RAIL_BLE_Deinit(RAIL_Handle_t h) { (void)h; }
RAIL_Status_t RAIL_BLE_ConfigPhy1MbpsViterbi(RAIL_Handle_t h) { (void)h; return RAIL_STATUS_NO_ERROR; }
RAIL_Status_t RAIL_SetStateTiming(RAIL_Handle_t h, RAIL_StateTiming_t *t) { (void)h; timing = *t; return RAIL_STATUS_NO_ERROR; }
RAIL_Status_t RAIL_SetRxTransitions(RAIL_Handle_t h, const RAIL_StateTransitions_t *t)
{ (void)h; CHECK(t->error != RAIL_RF_STATE_TX, "RAIL cannot answer a bad packet"); return RAIL_STATUS_NO_ERROR; }
RAIL_Status_t RAIL_SetTxTransitions(RAIL_Handle_t h, const RAIL_StateTransitions_t *t) { (void)h; (void)t; return RAIL_STATUS_NO_ERROR; }
RAIL_Status_t RAIL_ConfigEvents(RAIL_Handle_t h, RAIL_Events_t m, RAIL_Events_t e) { (void)h; (void)m; (void)e; return RAIL_STATUS_NO_ERROR; }
RAIL_Time_t RAIL_GetTime(void) { return now; }
void RAIL_Idle(RAIL_Handle_t h, RAIL_IdleMode_t m, bool w) { (void)h; (void)m; (void)w; st = S_IDLE; }
RAIL_RadioState_t RAIL_GetRadioState(RAIL_Handle_t h)
{ (void)h; return st == S_IDLE ? RAIL_RF_STATE_IDLE : st == S_TX ? RAIL_RF_STATE_TX : RAIL_RF_STATE_RX; }
RAIL_Status_t RAIL_BLE_ConfigChannelRadioParams(RAIL_Handle_t h, uint32_t crc, uint32_t aa, uint16_t ch, bool w)
{ (void)h; (void)w; CHECK(st == S_IDLE, "channel parameters changed while the radio is on");
  cfg_aa = aa; cfg_crc = crc; cfg_ch = ch; return RAIL_STATUS_NO_ERROR; }
uint16_t RAIL_WriteTxFifo(RAIL_Handle_t h, const uint8_t *d, uint16_t n, bool reset)
{ (void)h; CHECK(reset && n <= sizeof(fifo), "fifo");
  CHECK(st != S_TX || cmp(now, tx_start) < 0, "FIFO written while sending");
  memcpy(fifo, d, n); fifo_len = n; return n; }
RAIL_Status_t RAIL_StartTx(RAIL_Handle_t h, uint16_t ch, RAIL_TxOptions_t o, const RAIL_SchedulerInfo_t *i)
{ (void)h; (void)o; (void)i; rf_ch = (uint8_t)ch; st = S_TX; tx_start = now + timing.idleToTx;
  tx_end = tx_start + 8u * (fifo_len + 8u); air_aa = cfg_aa; air_crc = cfg_crc; return RAIL_STATUS_NO_ERROR; }
RAIL_Status_t RAIL_ScheduleRx(RAIL_Handle_t h, uint16_t ch, const RAIL_ScheduleRxConfig_t *c, const RAIL_SchedulerInfo_t *i)
{ (void)h; (void)i; CHECK(cmp(c->start, now) > 0, "receive window in the past");
  rf_ch = (uint8_t)ch; st = S_RX; rx_on = c->start; rx_off = c->end; rx_sched = true; air_aa = cfg_aa; air_crc = cfg_crc;
  CHECK(ll_rf_channel((uint8_t)cfg_ch) == ch, "whitening and RF channel differ"); return RAIL_STATUS_NO_ERROR; }
RAIL_RxPacketHandle_t RAIL_GetRxPacketInfo(RAIL_Handle_t h, RAIL_RxPacketHandle_t p, RAIL_RxPacketInfo_t *i)
{ (void)h; (void)p; memset(i, 0, sizeof(*i)); i->packetBytes = rx_pkt->len; i->firstPortionBytes = rx_pkt->len;
  i->firstPortionData = rx_pkt->pdu; return (RAIL_RxPacketHandle_t)rx_pkt; }
RAIL_Status_t RAIL_ReleaseRxPacket(RAIL_Handle_t h, RAIL_RxPacketHandle_t p) { (void)h; (void)p; return RAIL_STATUS_NO_ERROR; }
RAIL_Status_t RAIL_GetRxPacketDetailsAlt(RAIL_Handle_t h, RAIL_RxPacketHandle_t p, RAIL_RxPacketDetails_t *d)
{ (void)h; (void)p; d->timeReceived.packetTime = rx_pkt->end; return RAIL_STATUS_NO_ERROR; }
RAIL_Status_t RAIL_GetRxTimePreambleStartAlt(RAIL_Handle_t h, RAIL_RxPacketDetails_t *d)
{ (void)h; d->timeReceived.packetTime -= 8u * (d->timeReceived.totalPacketBytes + 5u); return RAIL_STATUS_NO_ERROR; }

/* ── the phone ──────────────────────────────────────────────────────────── */

static const uint8_t tag_addr[6] = { 1, 2, 3, 4, 5, 0xC6 };
#define AA  0x50655DABu
#define CRC 0xA1B2C3u

static struct {
    bool conn, gone, want_scan, want_conn, got_scan_rsp;
    uint32_t anchor, drift_acc; int ppm;
    uint16_t interval, event; uint8_t hop, unmapped, chm[5];
    uint16_t upd_at, new_interval, new_offset; bool upd; uint16_t chm_at; uint8_t chm2[5]; bool chm_upd;
    uint8_t sn, nesn; bool busy; uint8_t cur[29];
    uint8_t q[2048][29]; unsigned qw, qr;
    uint8_t in[300]; unsigned in_len; uint8_t att[300]; unsigned att_len; unsigned notifies; uint8_t note[40];
    uint8_t ctrl[30]; unsigned ctrl_len; bool terminated, sent_term;
    uint32_t sent_end; unsigned replies, events, silent;
    int loss;                                   /* percent, each way */
} P;

static bool lost(void) { return P.loss && rand() % 100 < P.loss; }

static uint8_t phone_channel(void)              /* channel selection #1, the textbook way */
{
    uint8_t used[37], n = 0;
    for (int c = 0; c < 37; c++) if (P.chm[c / 8] & (1 << (c % 8))) used[n++] = (uint8_t)c;
    P.unmapped = (uint8_t)((P.unmapped + P.hop) % 37);
    for (int i = 0; i < n; i++) if (used[i] == P.unmapped) return used[i];
    return used[P.unmapped % n];
}

static uint8_t conn_ch;
static void phone_send(uint32_t start)
{
    if (!P.busy) {
        if (P.qr != P.qw) memcpy(P.cur, P.q[P.qr++ % 2048], 29);
        else { P.cur[0] = 1; P.cur[1] = 0; }
        P.busy = true;
    }
    ph.on = true; ph.start = start; ph.aa = AA; ph.crc = CRC; ph.ch = ll_rf_channel(conn_ch);
    memcpy(ph.pdu, P.cur, 29);
    ph.pdu[0] = (uint8_t)((P.cur[0] & 3) | (P.nesn << 2) | (P.sn << 3) | ((P.qr != P.qw) << 4));
    ph.len = (uint8_t)(2 + P.cur[1]);
    ph.end = start + 8u * (ph.len + 8u);
    ph.corrupt = lost();
    P.sent_end = ph.end;
}

static void phone_next_event(void)
{
    uint32_t step = P.interval * 1250u;
    P.event++; P.events++;
    P.drift_acc += step;
    P.anchor += step;
    if (P.upd && P.event == P.upd_at) { P.upd = false; P.interval = P.new_interval; P.anchor += P.new_offset * 1250u + 700u; }
    if (P.chm_upd && P.event == P.chm_at) { P.chm_upd = false; memcpy(P.chm, P.chm2, 5); }
    int32_t d = (int32_t)(P.drift_acc / 1000u) * P.ppm / 1000;     /* the clocks run apart */
    if (d) { P.anchor += (uint32_t)d; P.drift_acc = 0; }
    conn_ch = phone_channel();
    if (P.gone) { ph.on = false; return; }
    phone_send(P.anchor);
}

static void phone_att(const uint8_t *d, unsigned n)
{
    if (d[0] == 0x1B) { P.notifies++; memcpy(P.note, d + 3, n - 3); return; }
    memcpy(P.att, d, n); P.att_len = n;
}

/* the tag has just sent something */
static void phone_hear(const uint8_t *pdu, unsigned len, uint32_t start, uint32_t end)
{
    if (!P.conn) {
        CHECK(air_aa == LL_ADV_AA && air_crc == LL_ADV_CRC, "advertising parameters");
        if ((pdu[0] & 15) == LL_SCAN_RSP) { P.got_scan_rsp = true; return; }
        CHECK((pdu[0] & 15) == LL_ADV_IND && len == 2u + pdu[1] && len <= 39, "ADV_IND");
        CHECK(memcmp(pdu + 2, tag_addr, 6) == 0, "AdvA");
        memset(&ph, 0, sizeof(ph));
        if (P.want_scan) {
            P.want_scan = false;
            ph.pdu[0] = LL_SCAN_REQ | 0xC0; ph.pdu[1] = 12; memcpy(ph.pdu + 8, tag_addr, 6); ph.len = 14;
        } else if (P.want_conn && rf_ch == 12) {                    /* connects on channel 38 */
            P.want_conn = false; P.conn = true;
            ph.pdu[0] = LL_CONNECT_IND | 0xC0; ph.pdu[1] = 34; memcpy(ph.pdu + 8, tag_addr, 6);
            uint8_t *q = ph.pdu + 14;
            for (int i = 0; i < 4; i++) q[i] = (uint8_t)(AA >> (8 * i));
            for (int i = 0; i < 3; i++) q[4 + i] = (uint8_t)(CRC >> (8 * i));
            q[7] = 3; q[8] = 5; q[10] = (uint8_t)P.interval; q[11] = (uint8_t)(P.interval >> 8);
            q[14] = 0x90; q[15] = 1;                                /* 4 s timeout */
            memcpy(q + 16, P.chm, 5); q[21] = (uint8_t)(P.hop | (1 << 5));  /* 250 ppm */
            ph.len = 36;
        } else return;
        ph.on = true; ph.start = end + 150; ph.end = ph.start + 8u * (ph.len + 8u);
        ph.aa = LL_ADV_AA; ph.crc = LL_ADV_CRC; ph.ch = rf_ch;
        if (P.conn) {
            P.anchor = ph.end + 1250u + 5u * 1250u + 1900u;         /* somewhere in the window */
            P.event = 0; P.unmapped = 0;
        }
        return;
    }
    int32_t gap = (int32_t)(start - P.sent_end);
    CHECK(gap >= 148 && gap <= 152, "answer after %d us, must be 150 +- 2", gap);
    P.replies++;
    if (lost()) { phone_next_event(); return; }
    uint8_t h = pdu[0];
    bool more = (h >> 4) & 1;
    if (((h >> 2) & 1) != P.sn) {                                   /* acknowledged */
        P.sn ^= 1; P.busy = false;
        if (P.cur[0] == 3 && P.cur[2] == 2) P.sent_term = true;
    }
    if (((h >> 3) & 1) == P.nesn) {                                 /* new data */
        P.nesn ^= 1;
        CHECK(len == 2u + pdu[1], "length");
        if ((h & 3) == 3) {
            memcpy(P.ctrl, pdu + 2, pdu[1]); P.ctrl_len = pdu[1];
            if (pdu[2] == 2) P.terminated = true;
        } else if (pdu[1]) {
            if ((h & 3) == 2) P.in_len = 0;
            memcpy(P.in + P.in_len, pdu + 2, pdu[1]); P.in_len += pdu[1];
            unsigned want = 4u + P.in[0] + 256u * P.in[1];
            CHECK(P.in_len <= want, "too much L2CAP data");
            if (P.in_len == want) { CHECK(P.in[2] == 4 || P.in[2] == 6, "CID"); phone_att(P.in + 4, want - 4); }
        }
    }
    if ((more || P.qr != P.qw || P.busy) && (uint32_t)(end - P.anchor) < P.interval * 1250u - 1500u) {
        phone_send(end + 150);
    } else {
        phone_next_event();
    }
}

static void phone_l2cap(uint8_t cid, const uint8_t *d, unsigned n)
{
    uint8_t b[300]; b[0] = (uint8_t)n; b[1] = (uint8_t)(n >> 8); b[2] = cid; b[3] = 0; memcpy(b + 4, d, n);
    for (unsigned p = 0; p < n + 4; p += 27) {
        uint8_t *q = P.q[P.qw++ % 2048]; unsigned k = n + 4 - p > 27 ? 27 : n + 4 - p;
        q[0] = p ? 1 : 2; q[1] = (uint8_t)k; memcpy(q + 2, b + p, k);
    }
}
static void phone_ctrl(const uint8_t *d, uint8_t n)
{ uint8_t *q = P.q[P.qw++ % 2048]; q[0] = 3; q[1] = n; memcpy(q + 2, d, n); }

/* ── the world ──────────────────────────────────────────────────────────── */

void ble_radio_event(RAIL_Handle_t handle, RAIL_Events_t ev);

static bool step(void)                          /* on to the next thing that happens */
{
    if (st == S_TX) {
        now = tx_end;
        uint8_t sent[256]; unsigned n = fifo_len; memcpy(sent, fifo, n);
        uint32_t s = tx_start, e = tx_end;
        st = S_RX; rx_sched = false; rx_on = e + timing.txToRx; rx_off = rx_on + timing.txToRxSearchTimeout;
        phone_hear(sent, n, s, e);
        now += 10;
        ble_radio_event(NULL, RAIL_EVENT_TX_PACKET_SENT);
        return true;
    }
    if (ph.on) {
        bool hear = st == S_RX && cmp(rx_on, ph.start) <= 0 && cmp(ph.start + 40u, rx_off) <= 0
                 && rf_ch == ph.ch && air_aa == ph.aa && air_crc == ph.crc;
        if (!hear && (st != S_RX || cmp(ph.end, rx_off) <= 0)) {    /* nobody heard it */
            now = ph.end; ph.on = false; P.silent++;
            if (P.conn) phone_next_event();
            return true;
        }
        if (hear) {
            static struct air got; got = ph; rx_pkt = &got; ph.on = false;
            now = got.end + (got.corrupt ? 10u : ISR_US);
            if (got.corrupt) {
                st = S_IDLE;
                if (P.conn) phone_next_event();
                ble_radio_event(NULL, RAIL_EVENT_RX_FRAME_ERROR);
                return true;
            }
            st = S_TX; tx_start = got.end + timing.rxToTx;          /* the automatic answer */
            ble_radio_event(NULL, RAIL_EVENT_RX_PACKET_RECEIVED);
            CHECK(cmp(now, tx_start) < 0, "answer not ready in time");
            if (st == S_TX && !(cmp(tx_start, got.end + timing.rxToTx))) tx_end = tx_start + 8u * (fifo_len + 8u);
            else if (P.conn && P.event == 0 && got.aa == LL_ADV_AA) { conn_ch = phone_channel(); phone_send(P.anchor); }
            return true;
        }
    }
    if (st == S_RX) {
        now = rx_off + 5u; st = S_IDLE;
        ble_radio_event(NULL, rx_sched ? RAIL_EVENT_RX_SCHEDULED_RX_END : RAIL_EVENT_RX_TIMEOUT);
        return true;
    }
    return false;
}

uint32_t pm_ms(void) { if (!step()) now += 100; return now / 1000u; }

/* ── the tag's application ──────────────────────────────────────────────── */

static uint8_t got[40000]; static unsigned got_n; static uint8_t stat[8] = { 0, 0xFF };
static void read_info(uint8_t *p) { for (int i = 0; i < 20; i++) p[i] = (uint8_t)(i + 1); }
static void read_status(uint8_t *p) { memcpy(p, stat, 8); }
static void message(const uint8_t *d, uint8_t n) { memcpy(got + got_n, d, n); got_n += n; }
static const struct gatt_app app = { "Ganymede-6C87", read_info, read_status, message };

static void run_until(bool *flag, unsigned limit, bool poll)
{
    for (unsigned i = 0; i < limit && ble_radio_connected() && !(flag && *flag); i++) {
        step(); ble_radio_tick();
        if (poll) while (gatt_poll()) { }
    }
}

static const uint8_t *ask(const uint8_t *d, unsigned n)
{
    P.att_len = 0; phone_l2cap(4, d, n);
    for (int i = 0; i < 4000 && !P.att_len; i++) { step(); ble_radio_tick(); gatt_poll(); CHECK(ble_radio_connected(), "lost: 0x%02X", ble_diag.last_end); }
    CHECK(P.att_len, "no answer to ATT 0x%02X", d[0]);
    return P.att;
}
#define ASK(...) ask((const uint8_t[]){ __VA_ARGS__ }, sizeof((const uint8_t[]){ __VA_ARGS__ }))

static void scenario(int loss, int ppm, uint16_t interval, uint32_t t0)
{
    static struct ble_adv gap;
    memset(&P, 0, sizeof(P)); memset(&ph, 0, sizeof(ph)); memset((void *)&ble_diag, 0, sizeof(ble_diag));
    now = t0; st = S_IDLE; got_n = 0;
    P.interval = interval; P.hop = 7; P.ppm = ppm; memset(P.chm, 0xFF, 4); P.chm[4] = 0x1F;
    memcpy(gap.addr, tag_addr, 6); gap.adv_len = 30; gap.rsp_len = 15;

    CHECK(ble_radio_start(&gap) == 0, "start");
    CHECK(!ble_radio_advertise() && ble_diag.tx == 3, "three silent advertisements, got %u", (unsigned)ble_diag.tx);
    P.want_scan = true;
    CHECK(!ble_radio_advertise() && P.got_scan_rsp, "scan response");
    P.want_conn = true;
    CHECK(ble_radio_advertise(), "connect");
    gatt_reset(&app);
    P.loss = loss;

    const uint8_t *r = ASK(0x02, 0xF7, 0x00);
    CHECK(r[0] == 3 && r[1] == 247, "MTU");
    r = ASK(0x10, 1, 0, 0xFF, 0xFF, 0x00, 0x28);
    CHECK(r[0] == 0x11 && r[1] == 6 && P.att_len == 14 && r[6] == 0 && r[7] == 0x18, "16-bit services");
    r = ASK(0x10, 7, 0, 0xFF, 0xFF, 0x00, 0x28);
    CHECK(r[0] == 0x11 && r[1] == 20 && r[2] == 7 && r[4] == 14 && r[6] == 1 && r[21] == 0x53, "ShelfKit service");
    r = ASK(0x10, 15, 0, 0xFF, 0xFF, 0x00, 0x28);
    CHECK(r[0] == 1 && r[4] == 0x0A, "end of services");
    r = ASK(0x08, 7, 0, 14, 0, 0x03, 0x28);
    CHECK(r[0] == 9 && r[1] == 21 && P.att_len == 2 + 3 * 21, "3 characteristics");
    CHECK(r[4] == 0x02 && r[5] == 9 && r[7] == 2 && r[25] == 0x0C && r[26] == 11 && r[46] == 0x12 && r[47] == 13, "declarations");
    r = ASK(0x04, 14, 0, 14, 0);
    CHECK(r[0] == 5 && r[1] == 1 && r[4] == 0x02 && r[5] == 0x29, "CCC descriptor");
    r = ASK(0x06, 1, 0, 0xFF, 0xFF, 0x00, 0x28, 1, 0, 0, 0, 0, 0, 0, 0x80, 0x54, 0x49, 0x4B, 0x46, 0x4C, 0x45, 0x48, 0x53);
    CHECK(r[0] == 7 && r[1] == 7 && r[3] == 14, "find the service by UUID");
    r = ASK(0x0A, 9, 0);  CHECK(r[0] == 0x0B && P.att_len == 21 && r[20] == 20, "read info");
    r = ASK(0x0A, 11, 0); CHECK(r[0] == 1 && r[4] == 2, "message is write-only");
    r = ASK(0x0A, 99, 0); CHECK(r[0] == 1 && r[4] == 1, "bad handle");
    r = ASK(0x12, 9, 0, 1); CHECK(r[0] == 1 && r[4] == 3, "info is read-only");
    r = ASK(0x16, 9, 0, 0, 0, 1); CHECK(r[0] == 1 && r[4] == 6, "prepared writes unsupported");
    CHECK(!gatt_notify_status(), "no notification before subscribing");
    r = ASK(0x12, 14, 0, 1, 0); CHECK(r[0] == 0x13, "subscribe");
    phone_l2cap(6, (const uint8_t[]){ 1, 3, 0, 1, 16, 0, 0 }, 7);   /* pairing */

    /* 30 kB of write commands, the interval and channel map changing on the way */
    static uint8_t want[40000]; unsigned n = 0;
    for (int k = 0; k < 125; k++) {
        uint8_t m[247]; m[0] = 0x52; m[1] = 11; m[2] = 0;
        for (int i = 0; i < 240; i++) m[3 + i] = want[n++] = (uint8_t)rand();
        phone_l2cap(4, m, 243);
        if (k == 20) {
            P.new_interval = (uint16_t)(interval == 12 ? 800 : 12); P.new_offset = 3; P.upd_at = (uint16_t)(P.event + 300); P.upd = true;
            uint8_t u[12] = { 0, 2, 3, 0, (uint8_t)P.new_interval, (uint8_t)(P.new_interval >> 8), 0, 0, 0x90, 1, (uint8_t)P.upd_at, (uint8_t)(P.upd_at >> 8) };
            phone_ctrl(u, 12);
        }
        if (k == 30) {
            memset(P.chm2, 0, 5); P.chm2[1] = 0xF0; P.chm2[4] = 0x11; P.chm_at = (uint16_t)(P.event + 400); P.chm_upd = true;
            uint8_t u[8] = { 1, 0, 0xF0, 0, 0, 0x11, (uint8_t)P.chm_at, (uint8_t)(P.chm_at >> 8) };
            phone_ctrl(u, 8);
        }
    }
    phone_ctrl((const uint8_t[]){ 0x14, 251, 0, 0x48, 8, 251, 0, 0x48, 8 }, 9);      /* length request */
    uint32_t t = now;
    for (int i = 0; i < 400000 && got_n < n; i++) { step(); ble_radio_tick(); if (i % 3 == 0) gatt_poll(); CHECK(ble_radio_connected(), "lost after %u B: 0x%02X", got_n, ble_diag.last_end); }
    CHECK(got_n == n && memcmp(got, want, n) == 0, "got %u of %u bytes", got_n, n);
    double secs = (now - t) / 1e6;
    run_until(NULL, 50, true);
    CHECK(P.ctrl[0] == 0x07 && P.ctrl[1] == 0x14, "unknown control PDU refused");
    while (P.upd || P.chm_upd) { step(); ble_radio_tick(); CHECK(ble_radio_connected(), "lost in an update: 0x%02X", ble_diag.last_end); }

    /* 22 s of panel refresh: the main loop does nothing, the link must hold */
    t = now;
    while ((uint32_t)(now - t) < 22000000u) { step(); CHECK(ble_radio_connected(), "lost while refreshing: 0x%02X", ble_diag.last_end); }
    stat[1] = 1; P.notifies = 0;
    CHECK(gatt_notify_status(), "notify");
    for (int i = 0; i < 3000 && !P.notifies; i++) step();
    CHECK(P.notifies == 1 && P.note[1] == 1, "status notification");

    static int how; unsigned silent = P.silent;
    CHECK(loss || silent == 0, "%u packets not heard on a perfect link", silent);
    if (how % 3 == 0) {                                             /* the phone hangs up */
        phone_ctrl((const uint8_t[]){ 2, 0x13 }, 2); run_until(NULL, 4000, true);
        CHECK(ble_diag.last_end == 0x13, "terminate by the phone: 0x%02X", ble_diag.last_end);
    } else if (how % 3 == 1) {                                      /* the tag hangs up */
        ll_terminate(); run_until(NULL, 4000, true);
        CHECK(P.terminated && ble_diag.last_end == LL_END_LOCAL, "terminate by the tag: 0x%02X", ble_diag.last_end);
    } else {                                                        /* the phone walks away */
        P.gone = true; t = now; run_until(NULL, 4000, true);
        CHECK(ble_diag.last_end == LL_END_TIMEOUT, "supervision timeout: 0x%02X", ble_diag.last_end);
        CHECK((uint32_t)(now - t) < 5100000u, "timeout took too long");
    }
    how++;
    CHECK(!ble_radio_connected(), "still connected");
    ble_radio_stop();
    printf("ok  loss %2d%%  drift %+4d ppm  interval %5.2f ms: 30 kB in %.1f s, %u events, %u not heard\n",
           loss, ppm, interval * 1.25, secs, P.events, silent);
}

int main(void)
{
    srand(1);
    scenario(0,    0, 12, 0);
    scenario(0,  250, 24, 0);
    scenario(0, -250, 80, 0xFFF00000u);         /* the microsecond clock wraps */
    scenario(0,  250, 12, 777);                 /* goes to a 1 s interval: the window must widen */
    scenario(0, -250, 12, 778);
    scenario(5,  100, 12, 0xFFFFF000u);
    scenario(20, -50, 24, 12345);
    scenario(20, 250,  6, 99999);

    /* malformed CONNECT_INDs */
    uint8_t c[36] = { 5, 34 };
    CHECK(!ll_connect(c, 36) && !ll_connect(c, 10), "nonsense CONNECT_IND accepted");
    printf("all Bluetooth tests passed\n");
    return 0;
}
