/**
 * @file main.c
 * @brief ShelfKit hub on a CC2510 USB adapter (2.4 GHz), for the CC2510 tags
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
 * chk makes the sum of all decoded bytes 0 mod 256. There is no panel on the adapter, so
 * the D (show an image on the hub) command answers "ERR cmd" and the banner says show=0.
 *
 * Differences from the Axsem hub: the main loop drives the radio (sl_poll), there are no
 * wtimers, and the host UART is received into a 256-byte interrupt ring instead of a single
 * holding register, so a command sent while the hub prints a line is no longer lost.
 */

#include <stdint.h>
#include "cc_hal.h"
#include "cc_rf.h"
#include "sl_cc.h"
#include "shelfmsg.h"
#include "shelfver.h"
#include "shelfboard.h"
#include "shelf_config.h"
#ifdef CC253X
#include "usb_cdc.h"
#endif

/* ── LEDs ─────────────────────────────────────────────────────────────── */

static void led_set(uint8_t pin, uint8_t on)
{
    uint8_t bit, level;

    if (pin == HUB_LED_NONE)
        return;
    bit = (uint8_t)(1u << (pin & 0x07));
    level = HUB_LED_ACTIVE_HIGH ? on : (uint8_t)!on;
    switch (pin >> 4) {
    case 0:
        P0DIR |= bit;
        if (level) P0 |= bit; else P0 &= (uint8_t)~bit;
        break;
    case 1:
        P1DIR |= bit;
        if (level) P1 |= bit; else P1 &= (uint8_t)~bit;
        break;
    default:
        P2DIR |= bit;
        if (level) P2 |= bit; else P2 &= (uint8_t)~bit;
        break;
    }
}

static void led_pulse(uint8_t pin, uint16_t ms)
{
    led_set(pin, 1);
    cc_delay_ms(ms);
    led_set(pin, 0);
}

static void fatal(void)
{
    for (;;)
        led_pulse(HUB_LED_RED, 200), cc_delay_ms(800);
}

/* ── state ────────────────────────────────────────────────────────────── */

static uint8_t __xdata rsp[SM_RSP_LEN];
static uint8_t __xdata delay_hint;
static uint8_t __xdata hub_led = SHELF_HUB_LED;
#define PREARM_SLOTS 32     /* keep equal to PREARM_SLOTS in ShelfKit-Server shelfkit/app.py */
static uint16_t __xdata prearmed[PREARM_SLOTS];
static uint16_t __xdata armed_src;
static uint8_t __xdata armed_seq;
static uint8_t __xdata led_lit;
static uint16_t __xdata led_t0;

#define BLK_MAX_FRAMES  16
#define BLK_MAX_BYTES   (3 + BLK_MAX_FRAMES * (1 + SL_MAX_PAYLOAD) + 1)
#define LINE_MAX        (1 + 2 * BLK_MAX_BYTES + 2)

static char __xdata line[LINE_MAX];
static uint16_t __xdata line_len;
static uint8_t __xdata line_overflow;
static uint8_t __xdata cmd_buf[2 + SL_MAX_PAYLOAD + 1];
static uint16_t __xdata cmd_dst;

static uint8_t __xdata blk_raw[BLK_MAX_BYTES];
static uint16_t __xdata blk_off[BLK_MAX_FRAMES];
static uint8_t __xdata blk_len[BLK_MAX_FRAMES];
static uint8_t __xdata blk_n;
static uint8_t __xdata blk_i;
static uint8_t __xdata blk_active;
static uint8_t __xdata blk_att;
static uint16_t __xdata blk_dst;

/* ── logging a received frame (format shared with the Axsem hub; the server parses it) ── */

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
        uint8_t i;
        log_puts(" flash=");
        for (i = 1; i < rx->len; i++)
            log_hex8(rx->payload[i]);
    }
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
            log_puts(" img=");
            log_dec(rx->payload[SM_POLL_IMG_ST]);
            log_puts("/");
            log_dec((uint16_t)rx->payload[SM_POLL_IMG_DS_LO] |
                    ((uint16_t)rx->payload[SM_POLL_IMG_DS_HI] << 8));
        }
        if (rx->len >= SM_POLL_EXT5_LEN) {
            log_puts(" board=");
            log_hex8(rx->payload[SM_POLL_BOARD]);
        }
    }
    log_nl();
}

/* ── host commands ────────────────────────────────────────────────────── */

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

/* Decodes line[1..] into out[] (at most max bytes). Returns the byte count, or 0 after
 * printing the reason (odd length, too long, bad hex digit or bad checksum). */
static uint16_t decode_line(uint8_t __xdata *out, uint16_t max, uint16_t min_digits)
{
    uint16_t digits = (uint16_t)(line_len - 1);
    uint16_t n, i;
    uint8_t sum = 0;
    int8_t hi, lo;

    if (digits < min_digits || (digits & 1)) {
        log_puts("ERR len\r\n");
        return 0;
    }
    n = (uint16_t)(digits / 2);
    if (n > max) {
        log_puts("ERR len\r\n");
        return 0;
    }
    for (i = 0; i < n; i++) {
        hi = hexval(line[1 + 2 * i]);
        lo = hexval(line[2 + 2 * i]);
        if (hi < 0 || lo < 0) {
            log_puts("ERR hex\r\n");
            return 0;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
        sum = (uint8_t)(sum + out[i]);
    }
    if (sum) {
        log_puts("ERR chk\r\n");
        return 0;
    }
    return n;
}

static void cmd_send(void)
{
    uint16_t n, dst;

    if (blk_active) {
        log_puts("ERR busy\r\n");
        return;
    }
    n = decode_line(cmd_buf, sizeof(cmd_buf), 6);
    if (!n)
        return;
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
    r = sl_send(blk_dst, SL_T_DATA, &blk_raw[blk_off[blk_i]], blk_len[blk_i]);
    if (r == SL_ERR_BUSY)
        return;
    if (r != SL_OK) {
        log_puts("ERR send\r\n");
        blk_active = 0;
    }
}

static void cmd_batch(void)
{
    uint16_t n, i, off = 3;

    /* also while a single S frame is in flight: its on_done() would be taken for frame 0 */
    if (blk_active || sl_busy()) {
        log_puts("ERR busy\r\n");
        return;
    }
    n = decode_line(blk_raw, sizeof(blk_raw), 8);
    if (!n)
        return;
    blk_dst = (uint16_t)blk_raw[0] | ((uint16_t)blk_raw[1] << 8);
    if (blk_dst == SHELF_NODE_ID || blk_dst == 0) {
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
        if (len == 0 || len > SL_MAX_PAYLOAD ||
            (uint16_t)off + 1u + len > (uint16_t)(n - 1)) {
            log_puts("ERR len\r\n");
            return;
        }
        blk_len[i] = len;
        blk_off[i] = (uint16_t)(off + 1);
        off = (uint16_t)(off + 1 + len);
    }
    if (off != (uint16_t)(n - 1)) {
        log_puts("ERR len\r\n");
        return;
    }
    blk_i = 0;
    blk_att = 0;
    blk_active = 1;
    batch_step();
}

static void log_banner(void)
{
    log_puts("*** ShelfKit hub, node ");
    log_hex16(SHELF_NODE_ID);
    log_puts(" net ");
    log_hex8(SHELF_NET_ID);
    log_puts(" dump=1 batch=1 show=0 board=");
    log_hex8(SHELF_BOARD_ID);
    log_puts(" led=");
    log_dec(hub_led);
    log_puts(" radio=" CC_RF_NAME " ch=");
    log_dec(CC_RF_CHANNEL);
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

static void cmd_prearm(void)
{
    int8_t a0, a1, a2, a3;
    uint16_t who;
    uint8_t i;

    if (line_len < 5) {
        log_puts("ERR hex\r\n");
        return;
    }
    a0 = hexval(line[1]);
    a1 = hexval(line[2]);
    a2 = hexval(line[3]);
    a3 = hexval(line[4]);
    if (a0 < 0 || a1 < 0 || a2 < 0 || a3 < 0) {
        log_puts("ERR hex\r\n");
        return;
    }
    who = (uint16_t)((a0 << 12) | (a1 << 8) | (a2 << 4) | a3);
    for (i = 0; i < PREARM_SLOTS; i++) {
        if (prearmed[i] == 0 || prearmed[i] == who) {
            prearmed[i] = who;
            break;
        }
    }
    log_puts(i == PREARM_SLOTS ? "ERR full\r\n" : "OK data\r\n");
}

static void host_line(void)
{
    if (line_overflow) {
        log_puts("ERR len\r\n");
    } else if (line_len) {
        switch (line[0]) {
        case 'P':
            log_puts("PONG\r\n");
            break;
        case 'V':
            log_banner();
            break;
        case 'Q':
            cmd_prearm();
            break;
        case 'L': {
            int8_t hi = (line_len >= 3) ? hexval(line[1]) : -1;
            int8_t lo = (line_len >= 3) ? hexval(line[2]) : -1;
            if (hi >= 0 && lo >= 0) {
                delay_hint = (uint8_t)((hi << 4) | lo);
                log_puts("OK delay\r\n");
            } else {
                log_puts("ERR hex\r\n");
            }
            break;
        }
        case 'G':
            if (line_len >= 2 && (line[1] == '0' || line[1] == '1')) {
                hub_led = (uint8_t)(line[1] - '0');
                if (!hub_led && led_lit) {
                    led_set(HUB_LED_GREEN, 0);
                    led_lit = 0;
                }
                log_puts(hub_led ? "OK led 1\r\n" : "OK led 0\r\n");
            } else {
                log_puts("ERR hex\r\n");
            }
            break;
        case 'S':
            cmd_send();
            break;
        case 'B':
            cmd_batch();
            break;
        default:            /* includes D: no panel on the adapter */
            log_puts("ERR cmd\r\n");
            break;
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
            return;         /* one command per pass: let the radio run between lines */
        } else if (c != '\r') {
            if (line_len < LINE_MAX)
                line[line_len++] = (char)c;
            else
                line_overflow = 1;
        }
    }
}

/* ── link callbacks ───────────────────────────────────────────────────── */

static void on_done(const struct sl_done __xdata *done)
{
    if (blk_active) {
        if (done->attempts > blk_att)
            blk_att = done->attempts;
        if (done->result != SL_OK) {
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

        rsp[SM_RSP_CMD] = SM_CMD_NONE;
        for (i = 0; i < PREARM_SLOTS; i++) {
            if (prearmed[i] == rx->src) {
                prearmed[i] = 0;
                rsp[SM_RSP_CMD] = SM_CMD_DATA;
                armed_src = rx->src;
                armed_seq = rx->seq;
                break;
            }
        }
        if (rx->dup && rx->src == armed_src && rx->seq == armed_seq)
            rsp[SM_RSP_CMD] = SM_CMD_DATA;
        rsp[SM_RSP_RSSI] = (uint8_t)(int8_t)rx->rssi;
        rsp[SM_RSP_DELAY] = delay_hint;
        sl_reply(rx, SL_T_POLL_RSP, rsp, SM_RSP_LEN);   /* answer first: the tag waits 60 ms */
        log_puts("RSP ");
        log_hex16(rx->src);
        log_puts(" cmd=");
        log_hex8(rsp[SM_RSP_CMD]);
        log_nl();
    }
    log_rx(rx);
    if (rx->type == SL_T_POLL && hub_led) {
        led_set(HUB_LED_GREEN, 1);
        led_lit = 1;
        led_t0 = cc_ms();
    }
}

#ifdef HUB_BOOT_DIAG
/* Start-up stages on the LEDs, without the timer:
 *   3 green blinks  = main() reached (and which LED is green)
 *   red solid       = stuck in cc_clock_init
 *   red, 2 dark gaps, then solid = clock done, stuck in/after cc_timer_init (interrupt storm)
 *   red fast blink  = clock done, the 1 ms timer does not tick
 *   red off         = timer ticks; the rest of the boot follows */
static void diag_spin(uint16_t n)
{
    volatile uint16_t i;

    for (i = 0; i < n; i++)
        ;
}

static void boot_diag_start(void)
{
    uint8_t k;

    for (k = 0; k < 3; k++) {
        led_set(HUB_LED_GREEN, 1);
        diag_spin(30000);
        led_set(HUB_LED_GREEN, 0);
        diag_spin(30000);
    }
}

static void boot_diag_clock(void)
{
    uint8_t k;

    for (k = 0; k < 2; k++) {           /* two dark gaps in the red: the clock switch is done */
        led_set(HUB_LED_RED, 0);
        diag_spin(40000);
        led_set(HUB_LED_RED, 1);
        diag_spin(40000);
    }
}

static void boot_diag_timer(void)
{
    uint8_t on = 0;

    while (cc_ms() < 500) {
        on ^= 1;
        led_set(HUB_LED_RED, on);
        diag_spin(15000);
    }
    led_set(HUB_LED_RED, 0);
}
#endif

void main(void)
{
#ifdef HUB_BOOT_DIAG
    boot_diag_start();
#endif
    led_set(HUB_LED_RED, 1);            /* red while booting: stuck red = hung in init */
    cc_clock_init();
#ifdef HUB_BOOT_DIAG
    boot_diag_clock();
#endif
    cc_timer_init();
#ifdef HUB_BOOT_DIAG
    boot_diag_timer();
#endif
    cc_uart_init();
    led_set(HUB_LED_GREEN, 0);
    led_set(HUB_LED_RED, 0);

#ifdef HUB_BOOT_DIAG
    led_set(HUB_LED_RED, 1);            /* red: banner + radio init */
#endif
    log_nl();
    log_banner();
    if (sl_init(SHELF_NODE_ID, SHELF_NET_ID, on_rx, on_done) != SL_OK) {
        log_puts("radio init failed\r\n");
        fatal();
    }
    log_puts("radio ok, listening\r\n");
#ifdef HUB_BOOT_DIAG
    led_set(HUB_LED_RED, 0);
#endif
    led_pulse(HUB_LED_GREEN, HUB_LED_BOOT_MS);

    for (;;) {
#ifdef CC253X
        {
            /* USB: the boot banner went nowhere (no host yet); repeat it when a
             * terminal or the server opens the port (DTR rises) */
            static uint8_t __xdata dtr_was;
            uint8_t d;

            usb_cdc_poll();
            d = usb_cdc_dtr();
            if (d && !dtr_was) {
                log_banner();
#ifdef HUB_BOOT_DIAG
                {
                    extern uint8_t __xdata usb_cdc_cfg_seen, usb_cdc_n_reset,
                                           usb_cdc_n_setcfg, usb_cdc_n_setup;
                    log_puts("usb diag: cfg=");
                    log_hex8(usb_cdc_configured());
                    log_puts(" seen=");
                    log_hex8(usb_cdc_cfg_seen);
                    log_puts(" resets=");
                    log_dec(usb_cdc_n_reset);
                    log_puts(" setcfg=");
                    log_dec(usb_cdc_n_setcfg);
                    log_puts(" setups=");
                    log_dec(usb_cdc_n_setup);
                    log_nl();
                }
#endif
            }
            dtr_was = d;
#ifdef HUB_BOOT_DIAG
            {
                /* heartbeat: red toggles every 256 ms while this loop runs;
                 * green = USB configured */
                uint8_t cfg = usb_cdc_configured();

                if (!led_lit)
                    led_set(HUB_LED_GREEN, cfg);
                led_set(HUB_LED_RED, (uint8_t)((cc_ms() >> 8) & 1));
            }
#endif
        }
#endif
        sl_poll();
        host_poll();
        if (blk_active && !sl_busy())
            batch_step();
        if (led_lit && (uint16_t)(cc_ms() - led_t0) >= HUB_LED_PULSE_MS) {
            led_set(HUB_LED_GREEN, 0);
            led_lit = 0;
        }
    }
}
