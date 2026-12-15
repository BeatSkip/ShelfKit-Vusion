/**
 * @file main.c
 * @brief ShelfKit tag firmware for the SES-imagotag G1 4.4" BWR (CC2510 + LPC1114)
 *
 * The same check-in cycle as the Axsem tags, on the 2.4 GHz CC2510 link (probes/mariner):
 *
 *   power-on   service screen (svc_layout.h), then the first POLL a second later
 *   POLL       to the hub; the POLL_RSP says "data follows" or not
 *   listen     only when data follows: receive for SHELF_LISTEN_MS, restarted by every
 *              DATA frame (an image is ~1100 frames, each one ACKed before it is handled)
 *   sleep      radio off until the next check-in (tag_sleep_s, pm.c)
 *
 * Images arrive as the usual SM_OP_IMG_BEGIN / CHUNK / END frames and are streamed straight
 * into the display co-processor: the CC2510 has 4 KB of RAM for a 30 KB frame. Two things
 * differ from the Axsem tags and must be done by the server for a G1:
 *   - the planes come RED first, then BLACK (the co-processor's order);
 *   - each plane is 400 x 300, 15000 bytes, MSB first, 0 = ink as on the Axsem tags (this
 *     firmware inverts it for the co-processor, which takes 1 = ink).
 * Compressed planes (ZCHUNK/ZEND) are refused for now.
 *
 * The node id and the check-in interval live in flash page 31 (idrec.c). Not there yet:
 * OTA, NFC, LEDs (none known on this board).
 */

#include <stdint.h>
#include "cc_hal.h"
#include "cc_gpio.h"
#include "cc_rf.h"
#include "sl_cc.h"
#include "shelfmsg.h"
#include "shelfver.h"
#include "shelfboard.h"
#include "g1epd.h"
#include "board.h"
#include "shelf_config.h"
#include "svc.h"
#include "pm.h"
#include "idrec.h"

static const struct g1_pins __code board_pins = {
    BOARD_G1_EN, BOARD_G1_EN_ON, BOARD_G1_EN2,
    BOARD_G1_CS, BOARD_G1_CLK, BOARD_G1_MOSI, BOARD_G1_BUSY
};
static struct g1_pins __xdata pins;

static uint16_t __xdata node_id;
static uint16_t __xdata poll_s = SHELF_POLL_IDLE_S;     /* idle interval, SM_OP_SET_POLL */
static uint32_t __xdata uptime_s;
static uint16_t __xdata awake_t0;                       /* cc_ms() at the last wake */

/* poll bookkeeping, reported in the next POLL */
static uint8_t __xdata last_attempts;
static int8_t __xdata last_rssi;
static uint8_t __xdata fails;
static uint8_t __xdata want_ext = 1;    /* the first poll after a reset carries the version */
static uint8_t __xdata poll_buf[SM_POLL_EXT5_LEN];

enum { PH_POLL, PH_WAIT, PH_LISTEN, PH_SLEEP };
static uint8_t __xdata phase;
static uint16_t __xdata next_s;         /* sleep before the next poll */
static uint16_t __xdata listen_t0;

/* image transfer */
static uint8_t __xdata img_active;
static uint8_t __xdata img_plane;       /* the plane expected next: RED, then BW */
static uint16_t __xdata img_off;        /* bytes of it received */
static uint8_t __xdata img_buf[SM_IMG_CHUNK];
static uint8_t __xdata img_st = 0xFF;   /* last refresh: 0 none, 1 done, 2 timeout, 0xFF none yet */
static uint16_t __xdata img_ds;         /* its duration, 0.1 s */
static uint8_t __xdata img_end_due;     /* END received: refresh from the main loop */

#define PLANE_BYTES     G1_PLANE_BYTES

/* ── helpers ──────────────────────────────────────────────────────────── */

/* Supply voltage in volts * 256: ADC on VDD/3 against the internal 1.25 V reference,
 * 12-bit decimation (11 bits plus sign, full scale 2047). */
static uint16_t vdd_read(void)
{
    int16_t v;

    ADCCON3 = 0x3F;                     /* EREF = 1.25 V, EDIV = 512 (12 bit), ECH = VDD/3 */
    while (!(ADCCON1 & 0x80))
        ;
    v = (int16_t)(((uint16_t)ADCH << 8) | ADCL) >> 4;
    if (v < 0)
        v = 0;
    return (uint16_t)(((uint32_t)v * 960u) / 2047u);   /* 3 * 1.25 * 256 = 960 */
}

static void hex_str(char *out, uint16_t v, uint8_t digits)
{
    static const char __code hx[] = "0123456789ABCDEF";

    out[digits] = 0;
    while (digits--) {
        out[digits] = hx[v & 15];
        v >>= 4;
    }
}

static char *dec_put(char *p, uint16_t v)
{
    char tmp[5];
    uint8_t n = 0;

    do {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n)
        *p++ = tmp[--n];
    return p;
}

/* Seeds the CC2510's random generator from receiver noise, so two tags that power up
 * together do not pick the same id. Radio must be in RX. */
static void random_seed(void)
{
    uint8_t i;

    for (i = 0; i < 16; i++) {
        cc_delay_us(200);
        RNDL = (uint8_t)(RSSI ^ (cc_ms() & 0xFF));
    }
}

static void chip_reset(void)
{
    WDCTL = 0x08 | 0x03;                /* watchdog on, shortest interval (~2 ms) */
    for (;;)
        ;
}

/* ── image transfer ───────────────────────────────────────────────────── */

static void img_abort(const char *why)
{
    log_puts("img abort: ");
    log_puts(why);
    log_nl();
    if (img_active)
        (void)g1_end(0, 0);             /* co-processor off */
    img_active = 0;
    img_st = 0;
}

static void img_begin(void)
{
    uint8_t r;

    if (img_active)
        (void)g1_end(0, 0);
    log_puts("img begin\r\n");
    r = g1_begin(G1_TEMP_DEFAULT, 300);
    if (r) {
        log_puts("img: co-processor did not start, err=");
        log_dec(r);
        log_nl();
        img_active = 0;
        img_st = 0;
        return;
    }
    img_active = 1;
    img_plane = SM_PLANE_RED;
    img_off = 0;
}

static void img_chunk(const uint8_t __xdata *m, uint8_t len)
{
    uint8_t plane = m[1], n, i, r;
    uint16_t off = (uint16_t)m[2] | ((uint16_t)m[3] << 8);

    if (!img_active || len <= SM_IMG_HDR)
        return;
    n = (uint8_t)(len - SM_IMG_HDR);
    if (plane != img_plane || off != img_off) {
        if (plane == SM_PLANE_BW && img_plane == SM_PLANE_RED && img_off == 0)
            img_abort("black plane first (a G1 needs RED first)");
        else
            img_abort("chunk out of order");
        return;
    }
    if (off + n > PLANE_BYTES) {
        img_abort("plane too long (G1 is 400x300)");
        return;
    }
    for (i = 0; i < n; i++)
        img_buf[i] = (uint8_t)~m[SM_IMG_HDR + i];      /* 0 = ink -> 1 = ink */
    r = g1_write(img_buf, n);
    if (r) {
        img_abort("co-processor stopped answering");
        return;
    }
    img_off += n;
    if (img_off == PLANE_BYTES && img_plane == SM_PLANE_RED) {
        img_plane = SM_PLANE_BW;
        img_off = 0;
    }
}

/* Runs from the main loop, not from on_rx: the refresh takes ~20 s and the END frame's ACK
 * has already gone out. */
static void img_finish(void)
{
    static uint16_t __xdata ms;
    uint8_t r;

    img_end_due = 0;
    if (!img_active)
        return;
    if (img_plane != SM_PLANE_BW || img_off != PLANE_BYTES) {
        img_abort("END before both planes");
        return;
    }
    img_active = 0;
    cc_rf_idle();                       /* nothing to hear during the refresh */
    log_puts("img refresh\r\n");
    ms = 0;
    r = g1_end(SHELF_REFRESH_MAX_MS, &ms);
    img_st = r == G1_OK ? 1 : 2;
    img_ds = ms / 100;
    log_puts("img done st=");
    log_dec(img_st);
    log_puts(" ms=");
    log_dec(ms);
    log_nl();
    cc_rf_listen();
}

/* ── ShelfLink handlers ───────────────────────────────────────────────── */

static void on_rx(const struct sl_rx __xdata *rx)
{
    const uint8_t __xdata *m = rx->payload;
    uint16_t v;

    if (rx->type != SL_T_DATA || !rx->len)
        return;
    listen_t0 = cc_ms();                /* the hub is talking: keep listening */
    switch (m[0]) {
    case SM_OP_IMG_BEGIN:
        img_begin();
        break;
    case SM_OP_IMG_CHUNK:
        img_chunk(m, rx->len);
        break;
    case SM_OP_IMG_END:
        img_end_due = 1;
        break;
    case SM_OP_IMG_ZCHUNK:
    case SM_OP_IMG_ZEND:
        if (img_active)
            img_abort("compressed planes not supported on the G1 yet");
        break;
    case SM_OP_SET_ID:
        if (rx->len < 3)
            break;
        v = (uint16_t)m[1] | ((uint16_t)m[2] << 8);
        if (v < 0x0002 || v >= 0xFFFE)
            break;
        cc_rf_idle();
        if (idrec_save(v, poll_s == SHELF_POLL_IDLE_S ? 0 : poll_s)) {
            node_id = v;
            log_puts("id set ");
            log_hex16(node_id);
        } else {
            log_puts("id record: write FAILED");
        }
        log_nl();
        cc_rf_listen();
        sl_set_local(node_id, SHELF_NET_ID);
        break;
    case SM_OP_SET_POLL:
        if (rx->len < 3)
            break;
        v = (uint16_t)m[1] | ((uint16_t)m[2] << 8);
        if (v >= SM_POLL_S_MIN) {
            poll_s = v;
            cc_rf_idle();
            if (!idrec_save(node_id, poll_s))
                log_puts("id record: write FAILED\r\n");
            cc_rf_listen();
        }
        log_puts("poll interval ");
        log_dec(poll_s);
        log_nl();
        break;
    case SM_OP_WIPE:
        log_puts("factory reset\r\n");
        cc_rf_idle();
        idrec_erase();
        chip_reset();
        break;
    default:
        log_puts("op ");
        log_dec(m[0]);
        log_puts(" not supported\r\n");
        break;
    }
}

static void on_done(const struct sl_done __xdata *done)
{
    const struct sl_rx __xdata *rsp = done->rsp;

    last_attempts = done->attempts;
    if (done->result == SL_OK && rsp && rsp->len >= 2) {
        fails = 0;
        want_ext = 0;
        last_rssi = (int8_t)rsp->rssi;
        log_puts("poll ok att=");
        log_dec(done->attempts);
        log_puts(" rssi=");
        log_sdec(rsp->rssi);
        log_nl();
        if (rsp->payload[SM_RSP_CMD] == SM_CMD_DATA) {
            listen_t0 = cc_ms();
            next_s = SHELF_POLL_ACTIVE_S;
            phase = PH_LISTEN;
            return;
        }
        next_s = poll_s;
        if (rsp->len >= SM_RSP_LEN && rsp->payload[SM_RSP_DELAY]) {
            /* the hub asks for a longer gap (busy, or night): minutes */
            next_s = (uint16_t)rsp->payload[SM_RSP_DELAY] * 60u;
        }
    } else {
        log_puts("poll: no answer\r\n");
        if (fails < 255)
            fails++;
        next_s = (uint16_t)SHELF_POLL_ACTIVE_S << (fails < 5 ? fails : 5);
        if (next_s > SHELF_POLL_MAX_S)
            next_s = SHELF_POLL_MAX_S;
    }
    phase = PH_SLEEP;
}

/* ── the cycle ────────────────────────────────────────────────────────── */

static void send_poll(void)
{
    uint16_t vdd = vdd_read();
    uint8_t len = SM_POLL_LEN;

    uptime_s += (uint16_t)(cc_ms() - awake_t0) / 1000u;
    awake_t0 = cc_ms();
    poll_buf[SM_POLL_UPTIME_LO] = (uint8_t)uptime_s;
    poll_buf[SM_POLL_UPTIME_HI] = (uint8_t)(uptime_s >> 8);
    poll_buf[SM_POLL_ATTEMPTS] = last_attempts;
    poll_buf[SM_POLL_RSSI] = (uint8_t)last_rssi;
    poll_buf[SM_POLL_VDD_LO] = (uint8_t)vdd;
    poll_buf[SM_POLL_VDD_HI] = (uint8_t)(vdd >> 8);
    if (want_ext) {
        poll_buf[SM_POLL_FW_MAJOR] = shelf_fw_info[SHELF_FW_INFO_MAJOR];
        poll_buf[SM_POLL_FW_MINOR] = shelf_fw_info[SHELF_FW_INFO_MINOR];
        poll_buf[SM_POLL_FW_PATCH] = shelf_fw_info[SHELF_FW_INFO_PATCH];
        poll_buf[SM_POLL_FW_BUILD_LO] = shelf_fw_info[SHELF_FW_INFO_BLO];
        poll_buf[SM_POLL_FW_BUILD_HI] = shelf_fw_info[SHELF_FW_INFO_BHI];
        poll_buf[SM_POLL_AVG_UA_LO] = 0;            /* no power estimate yet */
        poll_buf[SM_POLL_AVG_UA_HI] = 0;
        poll_buf[SM_POLL_LIFE_D_LO] = 0xFF;         /* n/a */
        poll_buf[SM_POLL_LIFE_D_HI] = 0xFF;
        poll_buf[SM_POLL_IMG_ST] = img_st;
        poll_buf[SM_POLL_IMG_DS_LO] = (uint8_t)img_ds;
        poll_buf[SM_POLL_IMG_DS_HI] = (uint8_t)(img_ds >> 8);
        poll_buf[SM_POLL_RADIO] = 0;                /* no radio profiles here */
        poll_buf[SM_POLL_FLAGS] = 0;
        poll_buf[SM_POLL_SAG] = 0xFF;               /* no load figures yet */
        poll_buf[SM_POLL_TEMP] = 0x80;
        poll_buf[SM_POLL_EPD_SAG] = 0xFF;
        poll_buf[SM_POLL_BOARD] = SHELF_BOARD_ID;   /* Io: the server matches OTA images on it */
        len = SM_POLL_EXT5_LEN;
    }
    if (sl_send(SL_NODE_HUB, SL_T_POLL, poll_buf, len) == SL_OK)
        phase = PH_WAIT;
}

static void service_screen(void)
{
#if SHELF_SERVICE_SCREEN
    static char __xdata s[SVC_VAR_MAX_LEN + 1];
    static uint16_t __xdata ms;
    uint16_t vdd = vdd_read();
    char *p;
    uint8_t r;

    hex_str(s, node_id, 4);
    svc_set_var(SVC_VAR_NODE, s);
    hex_str(s, SHELF_NET_ID, 2);
    svc_set_var(SVC_VAR_NET, s);

    p = dec_put(s, SHELF_FW_MAJOR);
    *p++ = '.';
    p = dec_put(p, SHELF_FW_MINOR);
    *p++ = '.';
    p = dec_put(p, SHELF_FW_PATCH);
    *p++ = '-';
    p = dec_put(p, SHELF_FW_BUILD);
    *p = 0;
    svc_set_var(SVC_VAR_FW, s);

    p = dec_put(s, vdd >> 8);                       /* volts */
    *p++ = '.';
    vdd = (uint16_t)(((vdd & 0xFF) * 100u) >> 8);   /* hundredths */
    *p++ = (char)('0' + vdd / 10);
    *p++ = (char)('0' + vdd % 10);
    *p++ = 'V';
    *p = 0;
    svc_set_var(SVC_VAR_VDD, s);

    s[0] = 'C';
    s[1] = 'H';
    p = dec_put(s + 2, CC_RF_CHANNEL);
    *p++ = ' ';
    /* 2400 MHz + channel x 199.95 kHz, rounded to whole MHz */
    p = dec_put(p, (uint16_t)(2400u + ((uint32_t)CC_RF_CHANNEL * 19995u + 50000u) / 100000u));
    *p++ = 'M';
    *p++ = 'H';
    *p++ = 'Z';
    *p = 0;
    svc_set_var(SVC_VAR_CHAN, s);
    svc_set_var(SVC_VAR_STATE, "SEARCHING HUB");

    cc_rf_idle();
    log_puts("service screen\r\n");
    ms = 0;
    r = svc_draw(&ms);
    log_puts("service screen r=");
    log_dec(r);
    log_puts(" ms=");
    log_dec(ms);
    log_nl();
    cc_rf_listen();
#endif
}

void main(void)
{
    uint8_t r;

    cc_clock_init();
    cc_timer_init();
    cc_uart_init();

    pins.en = board_pins.en;            /* SDCC 3.6 cannot copy structs */
    pins.en_on = board_pins.en_on;
    pins.en2 = board_pins.en2;
    pins.cs = board_pins.cs;
    pins.clk = board_pins.clk;
    pins.mosi = board_pins.mosi;
    pins.busy = board_pins.busy;
    g1_setup(&pins);                    /* co-processor off */

    r = sl_init(0xFFFE, SHELF_NET_ID, on_rx, on_done);
    node_id = idrec_node();
    if (idrec_poll_s() >= SM_POLL_S_MIN)
        poll_s = idrec_poll_s();
    if (node_id < 0x0002 || node_id >= 0xFFFE) {
        /* first boot, or after a wipe: a random id, kept from now on */
        random_seed();
        do {
            node_id = cc_random();
        } while (node_id < 0x0100 || node_id >= 0xFFFE);
        cc_rf_idle();
        if (!idrec_save(node_id, 0))
            log_puts("id record: write FAILED\r\n");
        cc_rf_listen();
    }
    sl_set_local(node_id, SHELF_NET_ID);
    pm_init();

    log_puts("\r\n*** ShelfKit G1 tag, node ");
    log_hex16(node_id);
    log_puts(" net ");
    log_hex8(SHELF_NET_ID);
    log_puts(" fw=");
    log_dec(SHELF_FW_MAJOR);
    log_puts(".");
    log_dec(SHELF_FW_MINOR);
    log_puts(".");
    log_dec(SHELF_FW_PATCH);
    log_puts("-");
    log_dec(SHELF_FW_BUILD);
    log_puts(" radio=" CC_RF_NAME " ch=");
    log_dec(CC_RF_CHANNEL);
    log_puts(" vdd=");
    log_hex16(vdd_read());
    log_nl();
    if (r) {
        log_puts("radio did not answer\r\n");
        for (;;)
            ;
    }

    service_screen();

    awake_t0 = cc_ms();
    next_s = SHELF_FIRST_POLL_S;
    phase = PH_SLEEP;

    for (;;) {
        sl_poll();
        if (img_end_due)
            img_finish();
        switch (phase) {
        case PH_POLL:
            send_poll();
            break;
        case PH_LISTEN:
            if (!img_active && (uint16_t)(cc_ms() - listen_t0) > SHELF_LISTEN_MS)
                phase = PH_SLEEP;
            break;
        case PH_SLEEP:
            if (sl_busy())
                break;
            log_puts("sleep ");
            log_dec(next_s);
            log_puts(" s\r\n");
            cc_rf_idle();
            uptime_s += (uint16_t)(cc_ms() - awake_t0) / 1000u;
            uptime_s += tag_sleep_s(next_s);
            awake_t0 = cc_ms();
            /* PM2 lost FSCAL3..1 (and the HS RC calibration): configure the radio again */
            (void)cc_rf_init();
            cc_rf_set_local(node_id, SHELF_NET_ID);
            phase = PH_POLL;
            break;
        default:                        /* PH_WAIT: on_done moves on */
            break;
        }
    }
}
