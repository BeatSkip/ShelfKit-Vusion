/**
 * @file main.c
 * @brief G1 4.4" pin finder: finds which CC2510 pins talk to the display co-processor
 *
 * No public pin map exists for the CC2510 side of the SES-imagotag G1 4.4" (PCB RFRTx006H).
 * What is known is the protocol of its LPC1114 display co-processor (see g1epd.h) and five
 * signal names: EN, CS, CLK, MOSI, BUSY. This firmware finds the pins by asking the board:
 *
 *  1. Hypotheses first, each a full start command with the 300 ms waits:
 *     - from a visual trace of atc1441's photo: EN = P0_0 + P1_0 (bridged), CS = P0_1,
 *       BUSY = P1_2, CLK/MOSI = USART0 alt.1 (P0_5/P0_3) or USART1 alt.2 (P1_5/P1_6)
 *     - each with EN active high and active low
 *  2. If none answers: a pin census (driven high / driven low / floating, by flipping the
 *     port pulls), then every pin is driven low and high in turn to find the one that
 *     powers the co-processor (new pins become driven = its outputs came alive).
 *  3. With the co-processor powered, every ordered (CS, CLK, MOSI) triple of the remaining
 *     pins gets the start command; a BUSY candidate that rises and falls again is a hit.
 *  4. A hit is verified with a whole frame - the pins it found, written on the panel in
 *     black with a red border. A refresh that keeps BUSY high > 1.5 s counts as success.
 *
 * Everything is logged at 115200 8N1 on a bit-banged TX pin, by default P2_2 (the debug
 * header's DC pad): unplug the CC Debugger after flashing, connect a USB-serial RX there.
 * The result also goes to flash page 31 (see "result log in flash" below), readable with
 * the CC Debugger: tooling/g1probe-read.py.
 *
 * Drives unknown pins: a pin is only driven when the census found nothing driving it, or
 * briefly (400 ms) while looking for EN. Run it on a tag you are prepared to lose.
 */

#include <stdint.h>
#include "cc_hal.h"
#include "cc_gpio.h"
#include "g1epd.h"
#include "g1font.h"
#include "cc_flash.h"

#ifndef G1_PASS_FIRST
#define G1_PASS_FIRST 1
#endif

#define NPINS 17
static const uint8_t __code all_pins[NPINS] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
    0x20
};

#define C_FLOAT 0
#define C_HIGH  1
#define C_LOW   2
#define C_ODD   3
#define C_OUT   4       /* we drive it */
static const char __code cls_ch[5] = {'.', 'H', 'L', '?', 'o'};

static uint8_t __xdata cls[NPINS];
static uint8_t __xdata base_cls[NPINS];
static uint8_t __xdata driving[NPINS];  /* 1 = we drive this pin, leave it alone in a census */
static struct g1_pins __xdata pins;

/* ── result log in flash ──────────────────────────────────────────────────
 * Everything that matters also goes into flash pages 30-31 as 8-byte records, so the result
 * can be read back with the CC Debugger (tooling/g1probe-read.py) when no serial adapter
 * is at hand. Record types (byte 0):
 *   0xA0  start          'G' '1' 'P' 'F'
 *   0x1r  try, result r  EN EN2 CS CLK MOSI BUSY EN_ON
 *   0x20  frame drawn    err refresh_ms lo hi
 *   0x30  EN search      n, then up to 3 x (pin, level)
 *   0x40  brute force    EN-index wake/5 EN level outputs
 *   0x41  CS done        cs
 *   0x50  FOUND          EN EN2 CS CLK MOSI BUSY EN_ON
 *   0x5F  nothing found
 */
#define FLOG_PAGE   30          /* pages 30 and 31: 256 records */
#define FLOG_ADDR   0x7800u
#define FLOG_END    0x8000u
static uint16_t __xdata flog_pos;
static uint8_t __xdata flog_rec[8];

static void flog_put(void)
{
    if (flog_pos >= FLOG_END)
        return;
    cc_flash_write(flog_pos, flog_rec, 8);
    flog_pos += 8;
    flog_rec[1] = flog_rec[2] = flog_rec[3] = flog_rec[4] = 0xFF;
    flog_rec[5] = flog_rec[6] = flog_rec[7] = 0xFF;
}

static void flog_pins(uint8_t type)
{
    flog_rec[0] = type;
    flog_rec[1] = pins.en;
    flog_rec[2] = pins.en2;
    flog_rec[3] = pins.cs;
    flog_rec[4] = pins.clk;
    flog_rec[5] = pins.mosi;
    flog_rec[6] = pins.busy;
    flog_rec[7] = pins.en_on;
    flog_put();
}

/* ── census ───────────────────────────────────────────────────────────── */

static void census(void)
{
    uint8_t i, up, dn;

    for (i = 0; i < NPINS; i++)
        if (!driving[i])
            cc_gpio_input(all_pins[i], CC_PULL_UP);
    cc_gpio_port_pull(0, 1);
    cc_gpio_port_pull(1, 1);
    cc_gpio_port_pull(2, 1);
    cc_delay_ms(2);
    for (i = 0; i < NPINS; i++)
        cls[i] = cc_gpio_read(all_pins[i]);         /* reading with pull-up */
    cc_gpio_port_pull(0, 0);
    cc_gpio_port_pull(1, 0);
    cc_gpio_port_pull(2, 0);
    cc_delay_ms(2);
    for (i = 0; i < NPINS; i++) {
        if (driving[i]) {
            cls[i] = C_OUT;
            continue;
        }
        up = cls[i];
        dn = cc_gpio_read(all_pins[i]);
        cls[i] = (up && !dn) ? C_FLOAT : (up && dn) ? C_HIGH : (!up && !dn) ? C_LOW : C_ODD;
    }
    /* leave everything pulled up: an idle CS high keeps the co-processor deselected */
    cc_gpio_port_pull(0, 1);
    cc_gpio_port_pull(1, 1);
    cc_gpio_port_pull(2, 1);
}

static void log_census(const char *title)
{
    uint8_t i;

    log_puts(title);
    log_puts(" P0=");
    for (i = 0; i < 8; i++)
        cc_uart_putc(cls_ch[cls[i]]);
    log_puts(" P1=");
    for (i = 8; i < 16; i++)
        cc_uart_putc(cls_ch[cls[i]]);
    log_puts(" P2_0=");
    cc_uart_putc(cls_ch[cls[16]]);
    log_nl();
}

static uint8_t idx_of(uint8_t pin)
{
    uint8_t i;

    for (i = 0; i < NPINS; i++)
        if (all_pins[i] == pin)
            return i;
    return 0xFF;
}

static void release_all(void)
{
    uint8_t i;

    for (i = 0; i < NPINS; i++) {
        driving[i] = 0;
        cc_gpio_input(all_pins[i], CC_PULL_UP);
    }
}

/* ── the result frame ─────────────────────────────────────────────────── */


#define TXT_LINES   9
#define TXT_COLS    22
#define TXT_SCALE   3
#define CELL_W      (6 * TXT_SCALE)
#define CELL_H      (10 * TXT_SCALE)
#define TXT_TOP     16
#define TXT_LEFT    8
static char __xdata text[TXT_LINES][TXT_COLS];
static uint8_t __xdata line_buf[G1_LINE_BYTES];

static void text_put(uint8_t row, uint8_t col, const char *s)
{
    while (*s && col < TXT_COLS)
        text[row][col++] = *s++;
}

static void text_pin(uint8_t row, uint8_t col, uint8_t pin)
{
    if (pin == CC_PIN_NONE) {
        text_put(row, col, "NONE");
        return;
    }
    text[row][col] = 'P';
    text[row][col + 1] = (char)('0' + (pin >> 4));
    text[row][col + 2] = '_';
    text[row][col + 3] = (char)('0' + (pin & 7));
}

static void build_text(void)
{
    uint8_t r, c;

    for (r = 0; r < TXT_LINES; r++)
        for (c = 0; c < TXT_COLS; c++)
            text[r][c] = ' ';
    text_put(0, 0, "SHELFKIT G1 PIN FINDER");
    text_put(2, 0, "EN");
    text_pin(2, 6, pins.en);
    text_put(2, 11, pins.en_on ? "HIGH" : "LOW");
    if (pins.en2 != CC_PIN_NONE)
        text_pin(2, 16, pins.en2);
    text_put(3, 0, "CS");
    text_pin(3, 6, pins.cs);
    text_put(4, 0, "CLK");
    text_pin(4, 6, pins.clk);
    text_put(5, 0, "MOSI");
    text_pin(5, 6, pins.mosi);
    text_put(6, 0, "BUSY");
    text_pin(6, 6, pins.busy);
    text_put(8, 0, "BLACK TEXT RED FRAME");
}

static void render_line(uint16_t y, uint8_t red)
{
    uint8_t i;
    uint16_t x;

    for (i = 0; i < G1_LINE_BYTES; i++)
        line_buf[i] = 0;
    if (red) {
        /* a 6 px red frame */
        if (y < 6 || y >= G1_H - 6) {
            for (i = 0; i < G1_LINE_BYTES; i++)
                line_buf[i] = 0xFF;
        } else {
            line_buf[0] = 0xFC;
            line_buf[G1_LINE_BYTES - 1] = 0x3F;
        }
        return;
    }
    if (y < TXT_TOP || y >= TXT_TOP + TXT_LINES * CELL_H)
        return;
    {
        uint8_t row = (uint8_t)((y - TXT_TOP) / CELL_H);
        uint8_t gy = (uint8_t)(((y - TXT_TOP) % CELL_H) / TXT_SCALE);

        if (gy >= 7)
            return;
        for (x = TXT_LEFT; x < TXT_LEFT + TXT_COLS * CELL_W && x < G1_W; x++) {
            uint8_t col = (uint8_t)((x - TXT_LEFT) / CELL_W);
            uint8_t gx = (uint8_t)(((x - TXT_LEFT) % CELL_W) / TXT_SCALE);
            char ch = text[row][col];

            if (gx >= 5 || ch < 0x20 || ch > 0x5F)
                continue;
            if (g1_font[ch - 0x20][gx] & (1u << gy))
                line_buf[x >> 3] |= (uint8_t)(0x80u >> (x & 7));
        }
    }
}

static uint8_t draw_result(void)
{
    static uint16_t __xdata refresh;
    uint16_t y;
    uint8_t r, plane;
    uint16_t __xdata *rp = &refresh;

    build_text();
    log_puts("verify: drawing the result frame\r\n");
    r = g1_begin(G1_TEMP_DEFAULT, 300);
    if (r) {
        log_puts("  start failed, err=");
        log_dec(r);
        log_nl();
        return r;
    }
    for (plane = 1; ; plane = 0) {          /* red first, then black */
        for (y = 0; y < G1_H; y++) {
            render_line(y, plane);
            r = g1_write(line_buf, G1_LINE_BYTES);
            if (r) {
                log_puts("  line ");
                log_dec(y);
                log_puts(plane ? " (red)" : " (black)");
                log_puts(" not acknowledged, err=");
                log_dec(r);
                log_nl();
                g1_power(0);
                return r;
            }
        }
        if (!plane)
            break;
    }
    r = g1_end(40000, rp);
    log_puts("  refresh ");
    log_dec(*rp);
    log_puts(" ms, err=");
    log_dec(r);
    log_nl();
    flog_rec[0] = 0x20;
    flog_rec[1] = r;
    flog_rec[2] = (uint8_t)*rp;
    flog_rec[3] = (uint8_t)(*rp >> 8);
    flog_put();
    if (r == G1_OK && *rp < 1500)
        r = G1_ERR_BUSY_LOW;                /* BUSY fell at once: no real refresh */
    return r;
}

/* ── tests ────────────────────────────────────────────────────────────── */

static void log_set(void)
{
    log_puts("EN=");
    cc_gpio_log_name(pins.en);
    if (pins.en2 != CC_PIN_NONE) {
        log_puts("+");
        cc_gpio_log_name(pins.en2);
    }
    log_puts(pins.en_on ? "(H)" : "(L)");
    log_puts(" CS=");
    cc_gpio_log_name(pins.cs);
    log_puts(" CLK=");
    cc_gpio_log_name(pins.clk);
    log_puts(" MOSI=");
    cc_gpio_log_name(pins.mosi);
    log_puts(" BUSY=");
    cc_gpio_log_name(pins.busy);
}

static uint8_t try_set(void)
{
    uint8_t r;

    release_all();
    g1_setup(&pins);
    log_puts("try ");
    log_set();
    r = g1_begin(G1_TEMP_DEFAULT, 300);
    log_puts(r ? (r == G1_ERR_BUSY_LOW ? " -> BUSY never rose" : " -> BUSY stuck high")
               : " -> ANSWERED");
    log_nl();
    flog_pins((uint8_t)(0x10 | (r & 0x0F)));
    if (r == G1_OK) {
        g1_power(0);
        cc_delay_ms(300);
        r = draw_result();
    }
    g1_power(0);
    cc_delay_ms(300);
    release_all();          /* nothing stays driven after a try */
    return r;
}

struct hyp { uint8_t en, en2, cs, clk, mosi, busy; };
static const struct hyp __code hyps[] = {
    {0x00, 0x10, 0x01, 0x05, 0x03, 0x12},   /* visual trace + USART0 alt.1 SPI pins */
    {0x00, 0x10, 0x01, 0x15, 0x16, 0x12},   /* visual trace + USART1 alt.2 SPI pins */
    {0x00, 0x10, 0x01, 0x03, 0x05, 0x12},   /* the same, CLK/MOSI swapped */
    {0x00, 0x10, 0x01, 0x16, 0x15, 0x12},
};

static uint8_t run_hypotheses(void)
{
    uint8_t h, pol;

    for (pol = 1; ; pol = 0) {
        for (h = 0; h < sizeof(hyps) / sizeof(hyps[0]); h++) {
            pins.en = hyps[h].en;
            pins.en_on = pol;
            pins.en2 = hyps[h].en2;
            pins.cs = hyps[h].cs;
            pins.clk = hyps[h].clk;
            pins.mosi = hyps[h].mosi;
            pins.busy = hyps[h].busy;
            if (try_set() == G1_OK)
                return 1;
        }
        if (!pol)
            break;
    }
    return 0;
}

/* EN candidates: (pin, level) that made other pins come alive */
#define MAX_EN 6
static uint8_t __xdata en_pin[MAX_EN], en_lvl[MAX_EN], en_score[MAX_EN], en_mate[MAX_EN];
static uint8_t __xdata cls_low[NPINS];  /* census while the pin under test is driven low */
static uint8_t __xdata n_en;

static void find_enable(void)
{
    uint8_t i, j, lvl, changed, mate, first;

    n_en = 0;
    release_all();
    census();
    for (i = 0; i < NPINS; i++)
        base_cls[i] = cls[i];
    log_census("census      ");

    for (i = 0; i < NPINS; i++) {
        first = n_en;
        mate = CC_PIN_NONE;
        for (lvl = 0; lvl < 2; lvl++) {
            cc_gpio_out(all_pins[i], lvl);
            driving[i] = 1;
            cc_delay_ms(400);
            census();
            changed = 0;
            for (j = 0; j < NPINS; j++) {
                if (j != i && cls[j] != base_cls[j])
                    changed++;
                if (!lvl)
                    cls_low[j] = cls[j];
                else if (j != i && base_cls[j] == C_FLOAT && cls_low[j] == C_LOW && cls[j] == C_HIGH)
                    mate = all_pins[j];     /* follows this pin both ways: same net */
            }
            if (changed) {
                log_puts("drive ");
                cc_gpio_log_name(all_pins[i]);
                cc_uart_putc(lvl ? 'H' : 'L');
                log_census(":");
                if (n_en < MAX_EN) {
                    en_pin[n_en] = all_pins[i];
                    en_lvl[n_en] = lvl;
                    en_score[n_en] = changed;
                    en_mate[n_en] = CC_PIN_NONE;
                    n_en++;
                }
            }
            driving[i] = 0;
            cc_gpio_input(all_pins[i], CC_PULL_UP);
            cc_delay_ms(300);
        }
        /* A bridged twin (atc1441's "bridge both points") must be driven with the pin, never
         * against it, and must not be tried as CS/CLK/MOSI. */
        for (j = first; j < n_en; j++)
            en_mate[j] = mate;
        if (mate != CC_PIN_NONE) {
            log_puts("  ");
            cc_gpio_log_name(all_pins[i]);
            log_puts(" and ");
            cc_gpio_log_name(mate);
            log_puts(" are one net\r\n");
        }
    }
    /* last resort: the co-processor might be powered all the time */
    if (n_en < MAX_EN) {
        en_pin[n_en] = CC_PIN_NONE;
        en_lvl[n_en] = 1;
        en_score[n_en] = 0;
        en_mate[n_en] = CC_PIN_NONE;
        n_en++;
    }
}

/* Sends the start command on (cs, clk, mosi) and reports which BUSY candidate rose. */
static uint8_t __xdata busy_cand[NPINS];

static uint8_t fast_start(uint8_t cs, uint8_t clk, uint8_t mosi, uint16_t wake_ms)
{
    uint8_t i, k, b, hit = 0xFF;
    static uint8_t __xdata before[NPINS];
    uint16_t t0;

    pins.cs = cs;
    pins.clk = clk;
    pins.mosi = mosi;
    cc_gpio_out(cs, 1);
    cc_gpio_out(clk, 0);
    cc_gpio_out(mosi, 0);
    cc_delay_ms(wake_ms);
    for (i = 0; i < NPINS; i++)
        before[i] = busy_cand[i] ? cc_gpio_read(all_pins[i]) : 1;
    cc_gpio_set(cs, 0);
    cc_delay_ms(1);
    for (k = 0; k < 2; k++) {
        b = k ? G1_TEMP_DEFAULT : 0x88;
        for (i = 0; i < 8; i++) {
            cc_gpio_set(mosi, (uint8_t)(b & 0x80));
            cc_gpio_set(clk, 1);
            b <<= 1;
            cc_gpio_set(clk, 0);
        }
        cc_delay_us(10);
    }
    cc_delay_ms(1);
    for (i = 0; i < NPINS; i++) {
        if (busy_cand[i] && !before[i] && cc_gpio_read(all_pins[i])) {
            /* it rose: it must also fall again within a second */
            t0 = cc_ms();
            while (cc_gpio_read(all_pins[i]) && (uint16_t)(cc_ms() - t0) < 1000)
                ;
            if (!cc_gpio_read(all_pins[i])) {
                hit = all_pins[i];
                break;
            }
        }
    }
    cc_gpio_input(cs, CC_PULL_UP);
    cc_gpio_input(clk, CC_PULL_UP);
    cc_gpio_input(mosi, CC_PULL_UP);
    return hit;
}

static uint8_t brute_force(uint8_t e, uint16_t wake_ms)
{
    uint8_t a, b, c, en_i, mate_i, busy, n_out = 0;
    static uint8_t __xdata outs[NPINS];

    release_all();
    pins.en = en_pin[e];
    pins.en_on = en_lvl[e];
    pins.en2 = en_mate[e];
    en_i = idx_of(pins.en);
    mate_i = idx_of(pins.en2);
    if (pins.en != CC_PIN_NONE) {
        cc_gpio_out(pins.en, pins.en_on);
        driving[en_i] = 1;
    }
    if (pins.en2 != CC_PIN_NONE) {
        cc_gpio_out(pins.en2, pins.en_on);
        driving[mate_i] = 1;
    }
    cc_delay_ms(400);
    census();
    log_puts("EN ");
    cc_gpio_log_name(pins.en);
    cc_uart_putc(pins.en_on ? 'H' : 'L');
    log_census(" powered");
    for (a = 0; a < NPINS; a++) {
        busy_cand[a] = (uint8_t)(a != en_i && a != mate_i); /* anything else may be BUSY */
        if (a != en_i && a != mate_i && (cls[a] == C_FLOAT || cls[a] == C_HIGH || base_cls[a] == C_FLOAT))
            outs[n_out++] = all_pins[a];                     /* only undriven pins are driven */
    }
    log_puts("  ");
    log_dec(n_out);
    flog_rec[0] = 0x40;
    flog_rec[1] = e;
    flog_rec[2] = (uint8_t)(wake_ms / 5);
    flog_rec[3] = pins.en;
    flog_rec[4] = pins.en_on;
    flog_rec[5] = n_out;
    flog_put();
    log_puts(" output candidates, wake ");
    log_dec(wake_ms);
    log_puts(" ms\r\n");

    for (a = 0; a < n_out; a++) {
        for (b = 0; b < n_out; b++) {
            if (b == a)
                continue;
            for (c = 0; c < n_out; c++) {
                if (c == a || c == b)
                    continue;
                busy_cand[idx_of(outs[a])] = 0;
                busy_cand[idx_of(outs[b])] = 0;
                busy_cand[idx_of(outs[c])] = 0;
                busy = fast_start(outs[a], outs[b], outs[c], wake_ms);
                busy_cand[idx_of(outs[a])] = 1;
                busy_cand[idx_of(outs[b])] = 1;
                busy_cand[idx_of(outs[c])] = 1;
                if (busy != 0xFF) {
                    pins.busy = busy;
                    log_puts("HIT ");
                    log_set();
                    log_nl();
                    if (try_set() == G1_OK)
                        return 1;
                    /* try_set released EN: power up again and go on */
                    if (pins.en != CC_PIN_NONE) {
                        cc_gpio_out(pins.en, pins.en_on);
                        driving[en_i] = 1;
                    }
                    if (pins.en2 != CC_PIN_NONE) {
                        cc_gpio_out(pins.en2, pins.en_on);
                        driving[mate_i] = 1;
                    }
                    cc_delay_ms(400);
                }
            }
        }
        log_puts("  CS ");
        cc_gpio_log_name(outs[a]);
        log_puts(" done\r\n");
        flog_rec[0] = 0x41;
        flog_rec[1] = outs[a];
        flog_put();
    }
    release_all();
    return 0;
}

void main(void)
{
    uint8_t e, pass;

    cc_clock_init();
    cc_timer_init();
    cc_uart_init();
    cc_delay_ms(100);
    log_nl();
    log_puts("*** ShelfKit G1 4.4 pin finder\r\n");
    cc_flash_erase_page(FLOG_PAGE);
    cc_flash_erase_page(FLOG_PAGE + 1);
    flog_pos = FLOG_ADDR;
    flog_rec[0] = 0xA0;
    flog_rec[1] = 'G';
    flog_rec[2] = '1';
    flog_rec[3] = 'P';
    flog_rec[4] = 'F';
    flog_put();

    if (run_hypotheses())
        goto found;
    log_puts("no hypothesis answered; searching\r\n");
    find_enable();
    flog_rec[0] = 0x30;
    flog_rec[1] = n_en;
    for (e = 0; e < 3 && e < n_en; e++) {
        flog_rec[2 + 2 * e] = en_pin[e];
        flog_rec[3 + 2 * e] = en_lvl[e];
    }
    flog_put();
    /* pass 0 (5 ms wake) found nothing on the first board: G1_PASS_FIRST=1 starts with
     * atc1441's full 300 ms wake */
    for (pass = G1_PASS_FIRST; pass < 2; pass++) {
        for (e = 0; e < n_en; e++) {
            /* pass 0: 5 ms with CS high; pass 1: atc1441's full 300 ms */
            if (brute_force(e, pass ? 300 : 5))
                goto found;
        }
    }
    log_puts("*** nothing found. Check power (battery contacts), and that nothing else\r\n");
    log_puts("    holds the pins (CC Debugger unplugged).\r\n");
    flog_rec[0] = 0x5F;
    flog_put();
    for (;;)
        ;

found:
    log_puts("*** FOUND ");
    log_set();
    flog_pins(0x50);
    log_nl();
    for (;;)
        ;
}
