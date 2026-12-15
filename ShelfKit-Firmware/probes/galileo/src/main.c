/**
 * @file main.c
 * @brief ShelfKit hub: always listening, answers tag polls, forwards host data to tags
 *
 * The radio runs in always-on receive mode (see platform/ax8052/shared/shelflink).
 * Every POLL a tag sends is answered with a POLL_RSP carrying the RSSI the hub
 * measured, which doubles as the tag's acknowledgement. Each frame is logged
 * on UART0 TX (PB4, 38400 8N1); the green LED toggles per valid frame. The
 * "POLL src=<addr> ..." line is the tag's announcement to the host.
 *
 * The host answers over UART0 RX (PB5) with line commands (see below) that make
 * the hub send a reliable DATA frame to a tag address - used to push images.
 * The main loop therefore never sleeps.
 *
 * The answer goes out before anything is logged - the tag only waits
 * SL_RSP_TIMEOUT_MS for it.
 */

#include <ax8052f143.h>
#include <libmftypes.h>
#include <libmfwtimer.h>
#include "axradio.h"
#include "shelfhw.h"
#include "shelflink.h"
#include "shelfmsg.h"
#include "shelfver.h"
#include "shelfboard.h"
#include "shelf_config.h"
#include "pwr.h"
#include "shelfradio.h"
#include "img_rx.h"

static uint8_t __xdata rsp[SM_RSP_LEN];
static uint8_t __xdata delay_hint;      /* 10 s units, 0 = no request */
uint8_t __xdata hub_led = SHELF_HUB_LED; /* green activity flashes; 'G' sets it, img_rx.c reads it */
/* Tags the host has data queued for: their next poll reply carries SM_CMD_DATA
 * so the tag keeps listening instead of closing its window after the grace. */
#define PREARM_SLOTS 32     /* keep PREARM_SLOTS in the server's shelfkit/app.py equal */
static uint16_t __xdata prearmed[PREARM_SLOTS];
/* The poll that last consumed a pre-arm. When the tag misses our reply it sends the
 * same poll again (retry, same seq); that copy must get the same "data follows",
 * or the tag closes its window on cmd=00 and the push misses it. */
static uint16_t __xdata armed_src;
static uint8_t __xdata armed_seq;
/* One-shot per-tag delay requests (W<addr><hh>): the next poll reply to that tag asks it to
 * wait hh*10 s before the following poll, instead of the fleet-wide L value. The server uses
 * it to spread tags whose check-ins have drifted together (Documentation/
 * parallel-push-investigation.md, option 3). Every tag firmware already honours the field. */
#define WAIT_SLOTS 32
static uint16_t __xdata wait_addr[WAIT_SLOTS];
static uint8_t __xdata wait_val[WAIT_SLOTS];

/* The green "a tag polled" flash. NOT shelfhw_led_pulse(): that busy-waits 50 ms with
 * no host RX pump and no radio service. The UART holds one byte, so a command the host
 * sent in reaction to the POLL line was lost whole (no answer at all - the server then
 * waited out its 6 s timeout and the tag's window closed), a longer line lost its
 * middle ("ERR chk"), and a second tag polling meanwhile got its reply too late
 * (SL_RSP_TIMEOUT_MS is 60 ms), retried, and was answered as a duplicate. The main loop
 * switches it off instead. */
static uint8_t __xdata led_lit;
static uint16_t __xdata led_t0;

static void log_rx(const struct sl_rx __xdata *rx)
{
    log_puts(rx->type == SL_T_POLL ? "POLL" : "DATA");
    log_puts(" src=");
    log_hex16(rx->src);
    log_puts(" seq=");
    log_hex8(rx->seq);
    log_puts(" rssi=");
    log_sdec(rx->rssi);
    if (rx->flags & SL_F_RETRY)
        log_puts(" retry");
    if (rx->dup)
        log_puts(" dup");
    if (rx->type == SL_T_DATA && rx->len > 0 && rx->payload[0] == SM_OP_FLASH_DATA) {
        /* a flash read-back frame from a tag: the host needs the bytes, and this
         * log is the only way back */
        uint8_t i;
        log_puts(" flash=");
        for (i = 1; i < rx->len; i++)
            log_hex8(rx->payload[i]);
    }
    if (rx->type == SL_T_DATA && rx->len > 0 && rx->payload[0] == SM_OP_MC_MISS) {
        /* a tag's report after a multicast update: chunk count, size, missing bitmap */
        uint8_t i;
        log_puts(" miss=");
        for (i = 1; i < rx->len; i++)
            log_hex8(rx->payload[i]);
    }
    /* 4-byte polls are the old firmware; 6-byte ones add the supply voltage.
     * Print each field only when the bytes are actually there. */
    if (rx->type == SL_T_POLL && rx->len >= 4) {
        log_puts(" up=");
        log_dec((uint16_t)rx->payload[SM_POLL_UPTIME_LO] |
                ((uint16_t)rx->payload[SM_POLL_UPTIME_HI] << 8));
        log_puts("s att=");
        log_dec(rx->payload[SM_POLL_ATTEMPTS]);
        log_puts(" hubrssi=");
        log_sdec((int8_t)rx->payload[SM_POLL_RSSI]);
        if (rx->len >= SM_POLL_LEN) {
            log_puts(" vdd=");
            log_hex16((uint16_t)rx->payload[SM_POLL_VDD_LO] |
                      ((uint16_t)rx->payload[SM_POLL_VDD_HI] << 8));
        }
        if (rx->len >= SM_POLL_EXT_LEN) {
            /* a poll the user started with an NFC tap: version and power stats */
            log_puts(" fw=");
            log_dec(rx->payload[SM_POLL_FW_MAJOR]);
            log_puts(".");
            log_dec(rx->payload[SM_POLL_FW_MINOR]);
            log_puts(".");
            log_dec(rx->payload[SM_POLL_FW_PATCH]);
            log_puts("-");
            log_dec((uint16_t)rx->payload[SM_POLL_FW_BUILD_LO] |
                    ((uint16_t)rx->payload[SM_POLL_FW_BUILD_HI] << 8));
            log_puts(" avg=");
            log_dec((uint16_t)rx->payload[SM_POLL_AVG_UA_LO] |
                    ((uint16_t)rx->payload[SM_POLL_AVG_UA_HI] << 8));
            log_puts("uA life=");
            log_dec((uint16_t)rx->payload[SM_POLL_LIFE_D_LO] |
                    ((uint16_t)rx->payload[SM_POLL_LIFE_D_HI] << 8));
            log_puts("d");
        }
        if (rx->len >= SM_POLL_EXT2_LEN && rx->payload[SM_POLL_IMG_ST] != 0xFF) {
            /* the tag's last panel refresh: result (EPD_BUSY_*) / length in 0.1 s */
            log_puts(" img=");
            log_dec(rx->payload[SM_POLL_IMG_ST]);
            log_puts("/");
            log_dec((uint16_t)rx->payload[SM_POLL_IMG_DS_LO] |
                    ((uint16_t)rx->payload[SM_POLL_IMG_DS_HI] << 8));
        }
        if (rx->len >= SM_POLL_EXT3_LEN) {
            /* 1.1.0-63: the radio profile it keeps, and its settings */
            log_puts(" radio=");
            log_dec(rx->payload[SM_POLL_RADIO]);
            log_puts(" pf=");
            log_hex8(rx->payload[SM_POLL_FLAGS]);
        }
        if (rx->len >= SM_POLL_EXT4_LEN) {
            /* the battery under load (1/256 V) and the die temperature */
            log_puts(" sag=");
            log_hex8(rx->payload[SM_POLL_SAG]);
            log_puts(" temp=");
            log_sdec((int8_t)rx->payload[SM_POLL_TEMP]);
            log_puts(" esag=");
            log_hex8(rx->payload[SM_POLL_EPD_SAG]);
        }
        if (rx->len >= SM_POLL_EXT5_LEN) {
            /* 1.1.0-69: the board type (shelfboard.h) */
            log_puts(" board=");
            log_hex8(rx->payload[SM_POLL_BOARD]);
        }
    }
    log_nl();
}

/* ── host commands on UART0 RX ───────────────────────────────────────────
 *
 * One command per line, hex only, '\n' terminated ('\r' ignored):
 *   P                          -> "PONG"
 *   Q<hhhh>                    -> data is queued for tag hhhh: flag its next poll
 *   U<hhhh>                    -> take that flag back: "OK unarm" (also when there was none)
 *   W<hhhh><hh>                -> the next reply to tag hhhh asks it to wait hh*10 s: "OK wait"
 *   L<hh>                      -> ask every tag to wait hh*10 s before the next poll
 *   G<0|1>                     -> green activity flashes off / on: "OK led 0|1"
 *   S<addr:4><payload...><chk:2>   reliable DATA frame to node addr
 *                              -> "SENT <addr> ok|fail att=N" when finished
 * chk makes the sum of all decoded bytes (addr, payload, chk) 0 mod 256. A bad
 * line is answered with "ERR <why>" and ignored; the host retries.
 */
/* A 'B' line carries up to BLK_MAX_FRAMES frames of SL_MAX_PAYLOAD bytes, each
 * prefixed with its length, plus address, count and checksum. */
/* 16 rather than 8: the line is one serial write per batch, and 16 still leaves the
 * hub's XRAM comfortable (see the ring size below). 32 is the ceiling with a power-of-two
 * host ring; 48 and 64 do not fit in the AX8052's 8 KB. */
/* 1.1.0-63: a frame can carry 132 bytes now, so the batch is capped in bytes rather than
 * frames: 16 short frames as before, or 8 of the 128-byte chunks. 16 x 133 would not fit
 * the 8 KB XRAM twice over (raw bytes + the hex line). */
#define BLK_MAX_FRAMES  16
#define BLK_MAX_BYTES   1100
#define LINE_MAX        (1 + 2 * BLK_MAX_BYTES + 2)

static char __xdata line[LINE_MAX];
static uint16_t __xdata line_len;   /* a B line is >255 characters */
static uint8_t __xdata line_overflow;
static uint8_t __xdata cmd_buf[2 + SL_MAX_PAYLOAD + 1];
static uint16_t __xdata cmd_dst;

/* ── batched DATA ─────────────────────────────────────────────────────────
 * One 'B' line carries several frames and the hub sends them back to back,
 * waiting for each acknowledgement, then answers with a single SENT. That
 * removes the per-frame serial round-trip, which was ~41 of the 44 ms a frame
 * used to cost - the air only needs ~3 ms. */
static uint8_t __xdata blk_raw[BLK_MAX_BYTES];
static uint16_t __xdata blk_off[BLK_MAX_FRAMES];   /* byte offsets up to BLK_MAX_BYTES */
static uint8_t __xdata blk_len[BLK_MAX_FRAMES];
static uint8_t __xdata blk_n;
static uint8_t __xdata blk_i;
static uint8_t __xdata blk_active;
static uint8_t __xdata blk_att;
static uint16_t __xdata blk_dst;
/* 'B' = every frame acknowledged, 'N' = a window (SL_T_WDATA, only the last frame - the
 * one with SL_W_ACK - waits for its ACK, which says how many arrived in order), 'M' =
 * multicast (SL_T_WDATA to a group address, nobody answers) */
static char __xdata blk_mode;
static uint16_t __xdata blk_t0;     /* when the last unacknowledged frame went out */
/* gap after a frame nobody acknowledges, in wake-up-timer ticks (~2 ms each): the tag
 * handles each frame (panel / flash / decoder) before the next one lands in its single
 * receive buffer */
#ifndef HUB_W_GAP_TICKS
#define HUB_W_GAP_TICKS 3
#endif

static void batch_step(void);
static void on_rx(const struct sl_rx __xdata *rx);
static void on_done(const struct sl_done __xdata *done);

static int8_t hexval(char c)
{
    if (c >= '0' && c <= '9')
        return (int8_t)(c - '0');
    if (c >= 'a' && c <= 'f')
        return (int8_t)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F')
        return (int8_t)(c - 'A' + 10);
    return -1;
}

static void cmd_send(void)
{
    uint16_t digits = (uint16_t)(line_len - 1);
    uint16_t n, i;
    uint8_t sum = 0;
    uint16_t dst;
    int8_t hi, lo;

    if (digits < 6 || (digits & 1)) {
        log_puts("ERR len\r\n");
        return;
    }
    if (blk_active) {                   /* a batch owns the radio */
        log_puts("ERR busy\r\n");
        return;
    }
    n = (uint8_t)(digits / 2);
    if (n > sizeof(cmd_buf)) {
        log_puts("ERR len\r\n");
        return;
    }
    for (i = 0; i < n; i++) {
        hi = hexval(line[1 + 2 * i]);
        lo = hexval(line[2 + 2 * i]);
        if (hi < 0 || lo < 0) {
            log_puts("ERR hex\r\n");
            return;
        }
        cmd_buf[i] = (uint8_t)((hi << 4) | lo);
        sum += cmd_buf[i];
    }
    if (sum) {
        log_puts("ERR chk\r\n");
        return;
    }
    dst = (uint16_t)cmd_buf[0] | ((uint16_t)cmd_buf[1] << 8);
    if (dst == SHELF_NODE_ID || dst == 0) {
        log_puts("ERR addr\r\n");
        return;
    }
    switch (sl_send(dst, SL_T_DATA, cmd_buf + 2, (uint8_t)(n - 3))) {
    case SL_OK:
        cmd_dst = dst;
        break;
    case SL_ERR_BUSY:
        log_puts("ERR busy\r\n");
        break;
    default:
        log_puts("ERR send\r\n");
        break;
    }
}

/* Send the next frame of the batch, or finish it. Called when a batch starts, from
 * on_done() after each acknowledgement, and from the main loop while one is
 * still waiting for the radio. */
static void batch_step(void)
{
    uint8_t r;

    if (blk_i >= blk_n) {
        log_puts("SENT ");
        log_hex16(blk_dst);
        log_puts(" ok att=");
        log_dec(blk_att);
        log_nl();
        blk_active = 0;
        return;
    }
    /* after a frame nobody acknowledged: a short gap, and the transmitter must be done */
    if (blk_mode != 'B' && (uint16_t)((uint16_t)wtimer0_curtime() - blk_t0) < HUB_W_GAP_TICKS)
        return;
    if (blk_mode != 'B' && !(blk_raw[blk_off[blk_i]] & SL_W_ACK)) {
        r = sl_send_once(blk_dst, SL_T_WDATA, &blk_raw[blk_off[blk_i]], blk_len[blk_i]);
        if (r == SL_ERR_BUSY)
            return;                 /* still sending the previous one */
        if (r == SL_OK) {
            blk_t0 = (uint16_t)wtimer0_curtime();
            if (blk_att < 1)
                blk_att = 1;
            blk_i++;
            return;                 /* the main loop sends the next */
        }
    } else {
        r = sl_send(blk_dst, blk_mode == 'B' ? SL_T_DATA : SL_T_WDATA,
                    &blk_raw[blk_off[blk_i]], blk_len[blk_i]);
        if (r == SL_ERR_BUSY)
            return;                     /* the main loop will try again */
    }
    if (r != SL_OK) {
        log_puts("ERR send\r\n");
        blk_active = 0;
    }
}

/* ── image for the hub's own panel ───────────────────────────────────────
 * D<msg...><chk:2>: msg is exactly the DATA payload a tag would receive over the air
 * (SM_OP_IMG_BEGIN / CHUNK / END, see shelfmsg.h), so img_rx.c is shared with the tag.
 * Chunks may be larger than the radio's, up to IMG_SER_CHUNK bytes. "OK img" is
 * printed once the message has been handled - BEGIN resets the panel and END waits
 * for the refresh (~15 s), during which the host must stay silent. */
#if HUB_DISPLAY
#define IMG_SER_CHUNK   128
static uint8_t __xdata img_buf[SM_IMG_HDR + IMG_SER_CHUNK];

static void cmd_img(void)
{
    uint16_t digits = (uint16_t)(line_len - 1);
    uint16_t n, i;
    uint8_t sum = 0;
    int8_t hi, lo;

    if (digits < 4 || (digits & 1)) {
        log_puts("ERR len\r\n");
        return;
    }
    n = (uint16_t)(digits / 2);
    if (n - 1 > sizeof(img_buf)) {
        log_puts("ERR len\r\n");
        return;
    }
    for (i = 0; i < n; i++) {
        hi = hexval(line[1 + 2 * i]);
        lo = hexval(line[2 + 2 * i]);
        if (hi < 0 || lo < 0) {
            log_puts("ERR hex\r\n");
            return;
        }
        img_buf[i] = (uint8_t)((hi << 4) | lo);
        sum = (uint8_t)(sum + img_buf[i]);
    }
    if (sum) {
        log_puts("ERR chk\r\n");
        return;
    }
    switch (img_rx_data(img_buf, (uint8_t)(n - 1))) {
    case IMG_RX_OK:
        log_puts("OK img\r\n");
        break;
    case IMG_RX_PENDING:                /* END: img_rx_poll() answers once the refresh is over */
        break;
    case IMG_RX_BUSY:
        log_puts("ERR busy\r\n");
        break;
    default:
        log_puts("ERR cmd\r\n");
        break;
    }
}

#endif /* HUB_DISPLAY */

static void cmd_batch(void)
{
    uint16_t digits = (uint16_t)(line_len - 1);
    uint16_t n, i, off = 3;
    uint8_t sum = 0;
    int8_t hi, lo;

    if (blk_active) {                   /* one batch at a time */
        log_puts("ERR busy\r\n");
        return;
    }
    if (digits < 8 || (digits & 1)) {
        log_puts("ERR len\r\n");
        return;
    }
    n = (uint16_t)(digits / 2);
    if (n > sizeof(blk_raw)) {
        log_puts("ERR len\r\n");
        return;
    }
    for (i = 0; i < n; i++) {
        hi = hexval(line[1 + 2 * i]);
        lo = hexval(line[2 + 2 * i]);
        if (hi < 0 || lo < 0) {
            log_puts("ERR hex\r\n");
            return;
        }
        blk_raw[i] = (uint8_t)((hi << 4) | lo);
        sum = (uint8_t)(sum + blk_raw[i]);
    }
    if (sum) {
        log_puts("ERR chk\r\n");
        return;
    }
    blk_dst = (uint16_t)blk_raw[0] | ((uint16_t)blk_raw[1] << 8);
    blk_mode = line[0];
    if (blk_dst == SHELF_NODE_ID || blk_dst == 0
        || ((blk_dst >= SM_MC_ADDR(0)) != (blk_mode == 'M'))) {   /* M only to a group */
        log_puts("ERR addr\r\n");
        return;
    }
    blk_n = blk_raw[2];
    if (blk_n == 0 || blk_n > BLK_MAX_FRAMES) {
        log_puts("ERR len\r\n");
        return;
    }
    for (i = 0; i < blk_n; i++) {
        uint8_t len;

        if (off >= n) {
            log_puts("ERR len\r\n");
            return;
        }
        len = blk_raw[off];
        if (len == 0 || len > SL_MAX_PAYLOAD || (blk_mode != 'B' && len < SL_W_HDR + 1) ||
            (uint16_t)off + 1u + len > (uint16_t)(n - 1)) {
            log_puts("ERR len\r\n");
            return;
        }
        blk_len[i] = len;
        blk_off[i] = (uint16_t)(off + 1);
        off = (uint16_t)(off + 1 + len);
    }
    if (off != (uint16_t)(n - 1)) {      /* trailing bytes: the line is malformed */
        log_puts("ERR len\r\n");
        return;
    }
    blk_i = 0;
    blk_att = 0;
    blk_t0 = (uint16_t)wtimer0_curtime() - HUB_W_GAP_TICKS;
    blk_active = 1;
    batch_step();
}

/* F<hh>: switch to radio profile hh (shelfradio.h). The radio is set up again from scratch
 * (reset, ranging, receive), ~50 ms; tags on another profile are not heard until the host
 * switches back. Not while a send is in flight. */
static void cmd_radio(void)
{
    int8_t hi = (line_len >= 3) ? hexval(line[1]) : -1;
    int8_t lo = (line_len >= 3) ? hexval(line[2]) : -1;
    uint8_t p;

    if (hi < 0 || lo < 0) {
        log_puts("ERR hex\r\n");
        return;
    }
    if (blk_active || sl_busy()) {
        log_puts("ERR busy\r\n");
        return;
    }
    p = (uint8_t)((hi << 4) | lo);
    if (!shelf_radio_select(p)) {
        log_puts("ERR radio\r\n");
        return;
    }
    if (sl_init(SHELF_NODE_ID, SHELF_NET_ID, on_rx, on_done) != AXRADIO_ERR_NOERROR) {
        log_puts("ERR radio init\r\n");
        return;
    }
    log_puts("OK radio ");
    log_dec(shelf_radio_profile);
    log_nl();
}

#if SHELF_HOST_RX_ISR
/* Auto-negotiated host UART speed (H1 = 115200, H4 = 460800). The hub always boots at
 * 115200 so consoles and older servers keep working. After switching up to 460800 the hub
 * waits HUB_BAUD_CONFIRM_MS for a P or V at the new rate; if none arrives (e.g. a bridge
 * that drops bytes at 460800), it drops back to 115200 on its own. */
#define HUB_BAUD_FAST       460800UL
#define HUB_BAUD_CONFIRM_MS 3000u
static uint8_t __xdata baud_mult = 1;
static uint8_t __xdata baud_confirm;
static uint16_t __xdata baud_t0;

static void cmd_baud(void)
{
    uint8_t want;

    if (line_len < 2 || (line[1] != '1' && line[1] != '4')) {
        log_puts("ERR baud\r\n");
        return;
    }
    if (blk_active || sl_busy()) {
        log_puts("ERR busy\r\n");
        return;
    }
    want = (uint8_t)(line[1] - '0');
    if (want == 4) {
        log_puts("OK baud 460800\r\n");
        if (baud_mult != 4) {
            host_uart_baud(HUB_BAUD_FAST);
            baud_mult = 4;
            baud_confirm = 1;
            baud_t0 = (uint16_t)wtimer0_curtime();
        }
    } else {
        log_puts("OK baud 115200\r\n");
        if (baud_mult != 1) {
            host_uart_baud(115200UL);
            baud_mult = 1;
        }
        baud_confirm = 0;
    }
}
#endif

/* Printed at boot and again for a V command: the host reads its capabilities
 * from this line, and the server may have started after the boot. */
static void log_banner(void)
{
    log_puts("*** ShelfKit hub, node ");
    log_hex16(SHELF_NODE_ID);
    log_puts(" net ");
    log_hex8(SHELF_NET_ID);
#if HUB_DISPLAY
    log_puts(" dump=1 batch=1 show=1 unarm=1 wait=1 bgshow=1 led=");
#else
    log_puts(" dump=1 batch=1 show=0 unarm=1 wait=1 bgshow=0 led=");
#endif
    log_dec(hub_led);
    log_puts(" win=1 mc=1 radio=");
    log_dec(shelf_radio_profile);
#if SHELF_HOST_RX_ISR
    log_puts(" fastbaud=460800");
#endif
    log_puts(" board=");
    log_hex8(SHELF_BOARD_ID);
    log_puts(" fw=");
    log_dec(SHELF_FW_MAJOR);
    log_puts(".");
    log_dec(SHELF_FW_MINOR);
    log_puts(".");
    log_dec(SHELF_FW_PATCH);
    log_puts("-");
    log_dec(SHELF_FW_BUILD);
    log_nl();
}

/* U<hhhh>: forget a pre-arm.  W<hhhh><hh>: a one-shot delay for that tag's next reply.
 * Everything in XRAM: the hub's internal RAM has no room left for the overlay. */
static int8_t __xdata uw_d[6];
static uint8_t __xdata uw_k;
static uint8_t __xdata uw_i;
static uint16_t __xdata uw_who;

static void cmd_unarm_wait(void)
{
    uint8_t want = (line[0] == 'W') ? 7 : 5;

    if (line_len < want) {
        log_puts("ERR hex\r\n");
        return;
    }
    for (uw_k = 0; uw_k < (uint8_t)(want - 1); uw_k++) {
        uw_d[uw_k] = hexval(line[1 + uw_k]);
        if (uw_d[uw_k] < 0) {
            log_puts("ERR hex\r\n");
            return;
        }
    }
    uw_who = (uint16_t)(((uint16_t)uw_d[0] << 12) | ((uint16_t)uw_d[1] << 8)
                        | ((uint16_t)uw_d[2] << 4) | (uint16_t)uw_d[3]);
    if (line[0] == 'U') {
        for (uw_i = 0; uw_i < PREARM_SLOTS; uw_i++)
            if (prearmed[uw_i] == uw_who)
                prearmed[uw_i] = 0;
        if (armed_src == uw_who)
            armed_src = 0;              /* a retried poll is no longer answered "data" */
        log_puts("OK unarm\r\n");
        return;
    }
    for (uw_i = 0; uw_i < WAIT_SLOTS; uw_i++) {
        if (wait_addr[uw_i] == uw_who || wait_addr[uw_i] == 0) {
            wait_val[uw_i] = (uint8_t)((uw_d[4] << 4) | uw_d[5]);
            wait_addr[uw_i] = wait_val[uw_i] ? uw_who : 0;
            break;
        }
    }
    log_puts(uw_i == WAIT_SLOTS ? "ERR full\r\n" : "OK wait\r\n");
}

static void host_line(void)
{
    if (line_overflow) {
        log_puts("ERR len\r\n");
    } else if (line_len) {
#if SHELF_HOST_RX_ISR
        if (baud_confirm && (line[0] == 'P' || line[0] == 'V'))
            baud_confirm = 0;       /* host confirmed the fast rate works */
#endif
        if (line[0] == 'P')
            log_puts("PONG\r\n");
        else if (line[0] == 'V')
            log_banner();
        else if (line[0] == 'Q') {
            /* Q<hhhh>: the host has data for that tag; flag its next poll */
            int8_t a0 = (line_len >= 5) ? hexval(line[1]) : -1;
            int8_t a1 = (line_len >= 5) ? hexval(line[2]) : -1;
            int8_t a2 = (line_len >= 5) ? hexval(line[3]) : -1;
            int8_t a3 = (line_len >= 5) ? hexval(line[4]) : -1;
            if (a0 >= 0 && a1 >= 0 && a2 >= 0 && a3 >= 0) {
                uint16_t who = (uint16_t)((a0 << 12) | (a1 << 8) | (a2 << 4) | a3);
                uint8_t i;
                for (i = 0; i < PREARM_SLOTS; i++) {
                    if (prearmed[i] == 0 || prearmed[i] == who) {
                        prearmed[i] = who;
                        break;
                    }
                }
                /* Say when the slots are full: printing OK regardless made the
                 * host believe a tag was pre-armed when it was not, and its next
                 * poll then closed after the 500 ms grace. */
                if (i == PREARM_SLOTS) {
                    log_puts("ERR full\r\n");
                } else {
                    log_puts("OK data\r\n");
                }
            } else {
                log_puts("ERR hex\r\n");
            }
        }
        else if (line[0] == 'U' || line[0] == 'W')
            cmd_unarm_wait();
        else if (line[0] == 'L') {
            /* L<hh>: ask every tag to wait hh*10 s longer before its next poll */
            int8_t hi = (line_len >= 3) ? hexval(line[1]) : -1;
            int8_t lo = (line_len >= 3) ? hexval(line[2]) : -1;
            if (hi >= 0 && lo >= 0) {
                delay_hint = (uint8_t)((hi << 4) | lo);
                log_puts("OK delay\r\n");
            } else {
                log_puts("ERR hex\r\n");
            }
        }
        else if (line[0] == 'G') {
            /* G0 / G1: the green activity flashes off / on (until the next reset) */
            if (line_len >= 2 && (line[1] == '0' || line[1] == '1')) {
                hub_led = (uint8_t)(line[1] - '0');
                if (!hub_led && led_lit) {
                    shelfhw_led(SHELFHW_LED_GREEN, 0);
                    led_lit = 0;
                }
                log_puts(hub_led ? "OK led 1

" : "OK led 0

");
            } else {
                log_puts("ERR hex

");
            }
        }
        else if (line[0] == 'S')
            cmd_send();
        else if (line[0] == 'B' || line[0] == 'N' || line[0] == 'M')
            cmd_batch();
        else if (line[0] == 'F')
            cmd_radio();
#if SHELF_HOST_RX_ISR
        else if (line[0] == 'H')
            cmd_baud();
#endif
#if HUB_DISPLAY
        else if (line[0] == 'D')
            cmd_img();
#endif
        else {
            log_puts("ERR cmd");
#if SHELF_HOST_RX_ISR
            log_puts(" b0=");
            log_hex8((uint8_t)line[0]);
            log_puts(" len=");
            log_dec(line_len);
            log_puts(" ov=");
            log_dec(host_rx_over);
            log_puts(" fe=");
            log_dec(host_rx_ferr);
#endif
            log_nl();
        }
    }
    line_len = 0;
    line_overflow = 0;
}

static void host_poll(void)
{
    int16_t c;

    while ((c = host_rx_getc()) >= 0) {
        if (c == '\n') {
            host_line();
        } else if (c != '\r') {
            if (line_len < LINE_MAX)
                line[line_len++] = (char)c;
            else
                line_overflow = 1;
        }
    }
}

static void on_done(const struct sl_done __xdata *done)
{
    if (blk_active) {
        if (done->attempts > blk_att)
            blk_att = done->attempts;
        if (done->result == SL_OK && blk_mode == 'N') {
            /* the window's last frame: its ACK says how many frames arrived in order */
            log_puts("SENT ");
            log_hex16(blk_dst);
            log_puts(" ok att=");
            log_dec(blk_att);
            log_puts(" win=");
            log_dec((done->rsp && done->rsp->len >= 2) ? done->rsp->payload[1] : 0);
            log_nl();
            blk_active = 0;
            return;
        }
        if (done->result != SL_OK) {
            /* Which frame of the batch was not acknowledged: without this the
             * only symptom is a whole batch failing, which says nothing about
             * whether it is the first frame (the tag is not listening yet) or a
             * later one (the window closed mid-transfer). */
            log_puts("BAT ");
            log_dec((uint8_t)(blk_i + 1));
            log_puts("/");
            log_dec(blk_n);
            log_puts(" no ack\r\n");
            log_puts("SENT ");
            log_hex16(blk_dst);
            log_puts(" fail att=");
            log_dec(blk_att);
            log_nl();
            blk_active = 0;
            return;
        }
        blk_i++;
        batch_step();
        return;
    }
    log_puts("SENT ");
    log_hex16(cmd_dst);
    log_puts(done->result == SL_OK ? " ok att=" : " fail att=");
    log_dec(done->attempts);
    log_nl();
}

static void on_rx(const struct sl_rx __xdata *rx)
{
    if (rx->type == SL_T_POLL) {
        uint8_t i;

        static uint8_t __xdata armed, waited;   /* XRAM: no internal RAM to spare */

        armed = PREARM_SLOTS;
        waited = WAIT_SLOTS;

        rsp[SM_RSP_CMD] = SM_CMD_NONE;
        /* The host queued something for this tag: say so in the reply, or the tag
         * closes its receiver after a 500 ms grace and the first frame of the
         * push has to win a race it usually loses. */
        for (i = 0; i < PREARM_SLOTS; i++) {
            if (prearmed[i] == rx->src) {
                armed = i;
                rsp[SM_RSP_CMD] = SM_CMD_DATA;
                break;
            }
        }
        /* a repeat of the poll that took the pre-arm: same answer */
        if (rx->dup && rx->src == armed_src && rx->seq == armed_seq)
            rsp[SM_RSP_CMD] = SM_CMD_DATA;
        rsp[SM_RSP_RSSI] = (uint8_t)(int8_t)rx->rssi;
        rsp[SM_RSP_DELAY] = delay_hint;
        for (i = 0; i < WAIT_SLOTS; i++) {
            if (wait_addr[i] == rx->src) {
                waited = i;
                if (wait_val[i] > delay_hint)
                    rsp[SM_RSP_DELAY] = wait_val[i];
                break;
            }
        }
        /* Consume the pre-arm and the wait only when the reply really went out (P11): a
         * reply the radio refused left the tag without "data follows", and its retry then
         * found the slot already empty. */
        if (sl_reply(rx, SL_T_POLL_RSP, rsp, SM_RSP_LEN) == SL_OK) {
            if (armed < PREARM_SLOTS) {
                prearmed[armed] = 0;
                armed_src = rx->src;
                armed_seq = rx->seq;
            }
            if (waited < WAIT_SLOTS)
                wait_addr[waited] = 0;
        }
        /* Which flag the tag was told: cmd=01 means "data follows, keep the
         * receiver open", 00 means "nothing queued, close after the grace". It
         * decides the whole push, so make it visible. */
        log_puts("RSP ");
        log_hex16(rx->src);
        log_puts(" cmd=");
        log_hex8(rsp[SM_RSP_CMD]);
        log_nl();
    }
    log_rx(rx);
    /* A tag announced itself: one short green flash. Deliberately not a
     * toggle - keeping the LED lit for the whole poll interval is what heated
     * the panel on the tag and made the frame look like a toggle here. */
    if (rx->type == SL_T_POLL && hub_led) {
        shelfhw_led(SHELFHW_LED_GREEN, 1);
        led_lit = 1;
        led_t0 = (uint16_t)wtimer0_curtime();
    }
}

void main(void)
{
    uint8_t r;

    shelfhw_init();
    pwr_park_u5();              /* PA2 (U5) has no pull: park it off rather than float */
#if SHELF_POWER_LINES
    pwr_init();
    pwr_on();
#endif
    log_puts("\r\n");
    /* dump=1: forwards tag DATA payloads (a flash read-back needs it)
     * batch=1: accepts a B line with several DATA frames (fast image pushes) */
    log_banner();

    r = sl_init(SHELF_NODE_ID, SHELF_NET_ID, on_rx, on_done);
    if (r != AXRADIO_ERR_NOERROR) {
        log_puts("radio init failed, err=");
        log_dec(r);
        log_nl();
        shelfhw_fatal(SHELFHW_LED_RED);
    }
    log_puts("radio ok, pll rng=");
    log_dec(axradio_get_pllrange());
    log_puts(", listening");
    log_nl();
    shelfhw_led_pulse(SHELFHW_LED_BLUE, SHELFHW_LED_BOOT_PULSE_MS);

    host_rx_init();
    for (;;) {
        shelfhw_poll_awake();
        host_poll();
        if (blk_active)
            batch_step();
#if HUB_DISPLAY
        img_rx_poll();
#endif
        if (led_lit && (uint16_t)((uint16_t)wtimer0_curtime() - led_t0)
                       >= SHELFHW_MS_TO_TICKS(SHELFHW_LED_PULSE_MS)) {
            shelfhw_led(SHELFHW_LED_GREEN, 0);
            led_lit = 0;
        }
#if SHELF_HOST_RX_ISR
        if (baud_confirm && (uint16_t)((uint16_t)wtimer0_curtime() - baud_t0)
                            >= SHELFHW_MS_TO_TICKS(HUB_BAUD_CONFIRM_MS)) {
            baud_confirm = 0;
            baud_mult = 1;
            host_uart_baud(115200UL);
            log_puts("OK baud 115200\r\n");
        }
#endif
    }
}
