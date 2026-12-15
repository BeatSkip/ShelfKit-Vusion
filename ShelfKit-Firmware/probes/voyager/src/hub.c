/**
 * @file hub.c
 * @brief The ShelfKit hub host protocol on one radio; a port of probes/mariner/src/main.c
 *
 * Same job and the same host protocol as probes/galileo, so ShelfKit-Server drives it unchanged:
 * the radio always listens, every tag POLL is answered at once (POLL_RSP with the RSSI the
 * hub measured and the pre-arm / delay flags) and then logged as "POLL src=..."; the host's
 * S / B lines become reliable DATA frames to a tag. See Documentation/wireless-link.md.
 *
 * Host -> hub, one line each, '\n' terminated, hex only:
 *   P            -> "PONG"
 *   V            -> the banner again (capabilities)
 *   Q<hhhh>      -> pre-arm tag hhhh: its next poll reply says "data follows"
 *   L<hh>        -> ask every tag to wait hh*10 s before the next poll
 *   G<0|1>       -> green activity flashes off / on
 *   S<addr:4><payload><chk:2>                 one reliable DATA frame
 *   B<addr:4><count:2>(<len:2><payload>)...<chk:2>   up to 16 frames back to back
 * chk makes the sum of all decoded bytes 0 mod 256. There is no panel, so D answers
 * "ERR cmd" and the banner says show=0. Every reply and log line keeps the exact text of
 * the 8051 hubs (lower-case hex, "\r\n"): the server parses it.
 */

#include <stdio.h>
#include <string.h>
#include "cdc_io.h"
#include "hub.h"
#include "hub_config.h"
#include "pico/time.h"
#include "shelfver.h"
#include "shelfboard.h"

#define OUT(...)    cdc_printf(h->itf, __VA_ARGS__)

static uint32_t now_ms(void)
{
    return to_ms_since_boot(get_absolute_time());
}

/* ── logging a received frame (format shared with the 8051 hubs) ──────── */

static void log_rx(struct hub *h, const struct sl_rx *rx)
{
    const uint8_t *p = rx->payload;
    char buf[400];
    int n;

    n = snprintf(buf, sizeof(buf), "%s src=%04x seq=%02x rssi=%d%s%s",
                 rx->type == SL_T_POLL ? "POLL" : "DATA", rx->src, rx->seq, rx->rssi,
                 (rx->flags & SL_F_RETRY) ? " retry" : "", rx->dup ? " dup" : "");
    if (rx->type == SL_T_DATA && rx->len > 0 && p[0] == SM_OP_FLASH_DATA) {
        uint8_t i;

        n += snprintf(buf + n, sizeof(buf) - (unsigned)n, " flash=");
        for (i = 1; i < rx->len && n < (int)sizeof(buf) - 3; i++)
            n += snprintf(buf + n, sizeof(buf) - (unsigned)n, "%02x", p[i]);
    }
    if (rx->type == SL_T_POLL && rx->len >= 4) {
        n += snprintf(buf + n, sizeof(buf) - (unsigned)n, " up=%us att=%u hubrssi=%d",
                      (unsigned)(p[SM_POLL_UPTIME_LO] | (p[SM_POLL_UPTIME_HI] << 8)),
                      p[SM_POLL_ATTEMPTS], (int8_t)p[SM_POLL_RSSI]);
        if (rx->len >= SM_POLL_LEN)
            n += snprintf(buf + n, sizeof(buf) - (unsigned)n, " vdd=%04x",
                          (unsigned)(p[SM_POLL_VDD_LO] | (p[SM_POLL_VDD_HI] << 8)));
        if (rx->len >= SM_POLL_EXT_LEN)
            n += snprintf(buf + n, sizeof(buf) - (unsigned)n, " fw=%u.%u.%u-%u avg=%uuA life=%ud",
                          p[SM_POLL_FW_MAJOR], p[SM_POLL_FW_MINOR], p[SM_POLL_FW_PATCH],
                          (unsigned)(p[SM_POLL_FW_BUILD_LO] | (p[SM_POLL_FW_BUILD_HI] << 8)),
                          (unsigned)(p[SM_POLL_AVG_UA_LO] | (p[SM_POLL_AVG_UA_HI] << 8)),
                          (unsigned)(p[SM_POLL_LIFE_D_LO] | (p[SM_POLL_LIFE_D_HI] << 8)));
        if (rx->len >= SM_POLL_EXT2_LEN && p[SM_POLL_IMG_ST] != 0xFF)
            n += snprintf(buf + n, sizeof(buf) - (unsigned)n, " img=%u/%u", p[SM_POLL_IMG_ST],
                          (unsigned)(p[SM_POLL_IMG_DS_LO] | (p[SM_POLL_IMG_DS_HI] << 8)));
        if (rx->len >= SM_POLL_EXT5_LEN)
            n += snprintf(buf + n, sizeof(buf) - (unsigned)n, " board=%02x", p[SM_POLL_BOARD]);
    }
    if (n > (int)sizeof(buf) - 3)
        n = (int)sizeof(buf) - 3;
    buf[n++] = '\r';
    buf[n++] = '\n';
    cdc_write(h->itf, buf, (unsigned)n);
}

/* ── host commands ────────────────────────────────────────────────────── */

static int hexval(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* Decodes line[1..] into out[] (at most max bytes). Returns the byte count, or 0 after
 * printing the reason (odd length, too long, bad hex digit or bad checksum). */
static unsigned decode_line(struct hub *h, uint8_t *out, unsigned max, unsigned min_digits)
{
    unsigned digits = h->line_len - 1, n, i;
    uint8_t sum = 0;

    if (digits < min_digits || (digits & 1)) {
        OUT("ERR len\r\n");
        return 0;
    }
    n = digits / 2;
    if (n > max) {
        OUT("ERR len\r\n");
        return 0;
    }
    for (i = 0; i < n; i++) {
        int hi = hexval(h->line[1 + 2 * i]), lo = hexval(h->line[2 + 2 * i]);

        if (hi < 0 || lo < 0) {
            OUT("ERR hex\r\n");
            return 0;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
        sum = (uint8_t)(sum + out[i]);
    }
    if (sum) {
        OUT("ERR chk\r\n");
        return 0;
    }
    return n;
}

static void cmd_send(struct hub *h)
{
    unsigned n;
    uint16_t dst;

    if (h->blk_active) {
        OUT("ERR busy\r\n");
        return;
    }
    n = decode_line(h, h->cmd_buf, sizeof(h->cmd_buf), 6);
    if (!n)
        return;
    dst = (uint16_t)(h->cmd_buf[0] | (h->cmd_buf[1] << 8));
    if (dst == SHELF_NODE_ID || dst == 0) {
        OUT("ERR addr\r\n");
        return;
    }
    switch (link_send(&h->link, dst, SL_T_DATA, h->cmd_buf + 2, (uint8_t)(n - 3))) {
    case SL_OK:
        h->cmd_dst = dst;
        break;
    case SL_ERR_BUSY:
        OUT("ERR busy\r\n");
        break;
    default:
        OUT("ERR send\r\n");
        break;
    }
}

static void batch_step(struct hub *h)
{
    uint8_t r;

    if (h->blk_i >= h->blk_n) {
        OUT("SENT %04x ok att=%u\r\n", h->blk_dst, h->blk_att);
        h->blk_active = false;
        return;
    }
    r = link_send(&h->link, h->blk_dst, SL_T_DATA, &h->blk_raw[h->blk_off[h->blk_i]],
                  h->blk_len[h->blk_i]);
    if (r == SL_ERR_BUSY)
        return;
    if (r != SL_OK) {
        OUT("ERR send\r\n");
        h->blk_active = false;
    }
}

static void cmd_batch(struct hub *h)
{
    unsigned n, i, off = 3;

    /* also while a single S frame is in flight: its on_done() would be taken for frame 0 */
    if (h->blk_active || link_busy(&h->link)) {
        OUT("ERR busy\r\n");
        return;
    }
    n = decode_line(h, h->blk_raw, sizeof(h->blk_raw), 8);
    if (!n)
        return;
    h->blk_dst = (uint16_t)(h->blk_raw[0] | (h->blk_raw[1] << 8));
    if (h->blk_dst == SHELF_NODE_ID || h->blk_dst == 0) {
        OUT("ERR addr\r\n");
        return;
    }
    h->blk_n = h->blk_raw[2];
    if (h->blk_n == 0 || h->blk_n > HUB_BLK_MAX_FRAMES) {
        OUT("ERR len\r\n");
        return;
    }
    for (i = 0; i < h->blk_n; i++) {
        uint8_t len;

        if (off >= n) {
            OUT("ERR len\r\n");
            return;
        }
        len = h->blk_raw[off];
        if (len == 0 || len > SL_MAX_PAYLOAD || off + 1u + len > n - 1) {
            OUT("ERR len\r\n");
            return;
        }
        h->blk_len[i] = len;
        h->blk_off[i] = (uint16_t)(off + 1);
        off += 1u + len;
    }
    if (off != n - 1) {
        OUT("ERR len\r\n");
        return;
    }
    h->blk_i = 0;
    h->blk_att = 0;
    h->blk_active = true;
    batch_step(h);
}

void hub_banner(struct hub *h)
{
    /* no "radio=<digits>": that key is the Axsem radio profile to the server */
    OUT("*** ShelfKit hub, node %04x net %02x dump=1 batch=1 show=0 board=%02x led=%u chip=%s "
        "ch=%u mcu=rp2350 fw=%u.%u.%u-%u\r\n",
        SHELF_NODE_ID, SHELF_NET_ID, SHELF_BOARD_ID, h->led_on, h->radio->name, h->radio->channel,
        SHELF_FW_MAJOR, SHELF_FW_MINOR, SHELF_FW_PATCH, SHELF_FW_BUILD);
    if (!h->radio_ok)
        OUT("radio init failed\r\n");
}

static void cmd_prearm(struct hub *h)
{
    int a0, a1, a2, a3;
    uint16_t who;
    unsigned i;

    if (h->line_len < 5) {
        OUT("ERR hex\r\n");
        return;
    }
    a0 = hexval(h->line[1]);
    a1 = hexval(h->line[2]);
    a2 = hexval(h->line[3]);
    a3 = hexval(h->line[4]);
    if (a0 < 0 || a1 < 0 || a2 < 0 || a3 < 0) {
        OUT("ERR hex\r\n");
        return;
    }
    who = (uint16_t)((a0 << 12) | (a1 << 8) | (a2 << 4) | a3);
    for (i = 0; i < HUB_PREARM_SLOTS; i++) {
        if (h->prearmed[i] == 0 || h->prearmed[i] == who) {
            h->prearmed[i] = who;
            break;
        }
    }
    OUT(i == HUB_PREARM_SLOTS ? "ERR full\r\n" : "OK data\r\n");
}

static void host_line(struct hub *h)
{
    if (h->line_overflow) {
        OUT("ERR len\r\n");
    } else if (h->line_len) {
        switch (h->line[0]) {
        case 'P':
            OUT("PONG\r\n");
            break;
        case 'V':
            hub_banner(h);
            break;
        case 'Q':
            cmd_prearm(h);
            break;
        case 'L': {
            int hi = h->line_len >= 3 ? hexval(h->line[1]) : -1;
            int lo = h->line_len >= 3 ? hexval(h->line[2]) : -1;

            if (hi >= 0 && lo >= 0) {
                h->delay_hint = (uint8_t)((hi << 4) | lo);
                OUT("OK delay\r\n");
            } else {
                OUT("ERR hex\r\n");
            }
            break;
        }
        case 'G':
            if (h->line_len >= 2 && (h->line[1] == '0' || h->line[1] == '1')) {
                h->led_on = (uint8_t)(h->line[1] - '0');
                OUT(h->led_on ? "OK led 1\r\n" : "OK led 0\r\n");
            } else {
                OUT("ERR hex\r\n");
            }
            break;
        case 'S':
            if (h->radio_ok)
                cmd_send(h);
            else
                OUT("ERR send\r\n");
            break;
        case 'B':
            if (h->radio_ok)
                cmd_batch(h);
            else
                OUT("ERR send\r\n");
            break;
        default:            /* includes D: no panel on this hub */
            OUT("ERR cmd\r\n");
            break;
        }
    }
    h->line_len = 0;
    h->line_overflow = false;
}

static void host_poll(struct hub *h)
{
    int c;

    while ((c = cdc_getc(h->itf)) >= 0) {
        if (c == '\n') {
            host_line(h);
            return;         /* one command per pass: let the radio run between lines */
        } else if (c != '\r') {
            if (h->line_len < HUB_LINE_MAX)
                h->line[h->line_len++] = (char)c;
            else
                h->line_overflow = true;
        }
    }
}

/* ── link callbacks ───────────────────────────────────────────────────── */

static void on_done(struct link *l, const struct sl_done *done)
{
    struct hub *h = l->user;

    if (h->blk_active) {
        if (done->attempts > h->blk_att)
            h->blk_att = done->attempts;
        if (done->result != SL_OK) {
            OUT("BAT %u/%u no ack\r\n", h->blk_i + 1u, h->blk_n);
            OUT("SENT %04x fail att=%u\r\n", h->blk_dst, h->blk_att);
            h->blk_active = false;
            return;
        }
        h->blk_i++;
        batch_step(h);
        return;
    }
    OUT("SENT %04x %s att=%u\r\n", h->cmd_dst, done->result == SL_OK ? "ok" : "fail",
        done->attempts);
}

static void on_rx(struct link *l, const struct sl_rx *rx)
{
    struct hub *h = l->user;

    if (rx->type == SL_T_POLL) {
        unsigned i;

        h->rsp[SM_RSP_CMD] = SM_CMD_NONE;
        for (i = 0; i < HUB_PREARM_SLOTS; i++) {
            if (h->prearmed[i] == rx->src) {
                h->prearmed[i] = 0;
                h->rsp[SM_RSP_CMD] = SM_CMD_DATA;
                h->armed_src = rx->src;
                h->armed_seq = rx->seq;
                break;
            }
        }
        if (rx->dup && rx->src == h->armed_src && rx->seq == h->armed_seq)
            h->rsp[SM_RSP_CMD] = SM_CMD_DATA;
        h->rsp[SM_RSP_RSSI] = (uint8_t)(int8_t)rx->rssi;
        h->rsp[SM_RSP_DELAY] = h->delay_hint;
        link_reply(l, rx, SL_T_POLL_RSP, h->rsp, SM_RSP_LEN);  /* answer first: the tag waits 60 ms */
        OUT("RSP %04x cmd=%02x\r\n", rx->src, h->rsp[SM_RSP_CMD]);
        h->last_poll_ms = now_ms();
    }
    log_rx(h, rx);
}

/* ── public ───────────────────────────────────────────────────────────── */

bool hub_init(struct hub *h, uint8_t itf, struct radio *r)
{
    memset(h, 0, sizeof(*h));
    h->itf = itf;
    h->radio = r;
    h->led_on = 1;
    h->radio_ok = link_init(&h->link, r, SHELF_NODE_ID, SHELF_NET_ID, on_rx, on_done, h) == SL_OK;
    return h->radio_ok;
}

void hub_task(struct hub *h)
{
    if (cdc_opened(h->itf)) {
        /* the boot banner went nowhere (no host yet): repeat it when the port opens */
        hub_banner(h);
        if (h->radio_ok)
            OUT("radio ok, listening\r\n");
    }
    if (h->radio_ok) {
        link_poll(&h->link);
        if (h->blk_active && !link_busy(&h->link))
            batch_step(h);
    }
    host_poll(h);
}
