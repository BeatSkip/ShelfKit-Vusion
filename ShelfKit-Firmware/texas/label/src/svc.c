/**
 * @file svc.c
 * @brief The G1 service screen: renders svc_layout.h one line at a time, see svc.h
 *
 * For every panel line the items that cross it are painted into two 50-byte line masks
 * (black, red), in list order, so a later item wins. The red plane goes first (the
 * co-processor wants it that way), then the black one; each line is rendered twice, once
 * per plane, which costs CPU time but no RAM.
 */

#include <stdint.h>
#include "cc_hal.h"
#include "g1epd.h"
#include "g1font.h"
#include "svc.h"
#include "svc_layout.h"

static char __xdata vars[7][SVC_VAR_MAX_LEN + 1];
static uint8_t __xdata m_black[G1_LINE_BYTES];
static uint8_t __xdata m_red[G1_LINE_BYTES];

void svc_set_var(uint8_t var, const char *s)
{
    uint8_t i = 0;

    if (var == SVC_VAR_NONE || var > 6)
        return;
    while (s[i] && i < SVC_VAR_MAX_LEN) {
        vars[var][i] = s[i];
        i++;
    }
    vars[var][i] = 0;
}

static uint8_t __xdata span_c;

/* pixels x0..x1 (inclusive, already clipped) become colour span_c */
static void span(uint16_t x0, uint16_t x1)
{
    uint16_t x;
    uint8_t b, m;

    for (x = x0; x <= x1; ) {
        b = (uint8_t)(x >> 3);
        if (!(x & 7) && x + 7 <= x1) {          /* a whole byte */
            m_black[b] = span_c == SVC_BLACK ? 0xFF : 0;
            m_red[b] = span_c == SVC_RED ? 0xFF : 0;
            x += 8;
            continue;
        }
        m = (uint8_t)(0x80u >> (x & 7));
        m_black[b] &= (uint8_t)~m;
        m_red[b] &= (uint8_t)~m;
        if (span_c == SVC_BLACK)
            m_black[b] |= m;
        else if (span_c == SVC_RED)
            m_red[b] |= m;
        x++;
    }
}

static void span_clip(int16_t x0, int16_t x1)
{
    if (x1 < 0 || x0 >= SVC_W)
        return;
    if (x0 < 0)
        x0 = 0;
    if (x1 >= SVC_W)
        x1 = SVC_W - 1;
    span((uint16_t)x0, (uint16_t)x1);
}

static const char *item_text(const struct svc_item __code *it)
{
    return it->var ? (const char *)vars[it->var] : (const char *)it->text;
}

static uint8_t text_len(const char *s)
{
    uint8_t n = 0;

    while (s[n])
        n++;
    return n;
}

static void render_line(uint16_t y)
{
    uint8_t i, k, gx, gy, sc, bits;
    int16_t x, xc;
    const struct svc_item __code *it;
    const char *s;
    char ch;

    for (i = 0; i < G1_LINE_BYTES; i++) {
        m_black[i] = 0;
        m_red[i] = 0;
    }
    for (k = 0; k < SVC_LAYOUT_N; k++) {
        it = &svc_layout[k];
        span_c = it->colour;
        if (it->op == SVC_FILL) {
            if (y >= it->y && y < it->y + it->h && it->w)
                span_clip((int16_t)it->x, (int16_t)(it->x + it->w - 1));
            continue;
        }
        if (it->op != SVC_TEXT)
            continue;
        sc = (uint8_t)it->w;
        if (!sc || y < it->y || y >= it->y + 7u * sc)
            continue;
        gy = (uint8_t)((y - it->y) / sc);
        s = item_text(it);
        x = (int16_t)it->x;
        if (it->h != SVC_LEFT) {
            xc = (int16_t)(text_len(s) * 6u * sc - sc);
            x -= it->h == SVC_CENTER ? xc / 2 : xc;
        }
        while ((ch = *s++) != 0) {
            if (ch >= 'a' && ch <= 'z')
                ch -= 32;
            if (ch >= G1_FONT_FIRST && ch <= G1_FONT_LAST) {
                for (gx = 0; gx < 5; gx++) {
                    bits = g1_font[ch - G1_FONT_FIRST][gx];
                    if (bits & (1u << gy))
                        span_clip(x + gx * sc, x + gx * sc + sc - 1);
                }
            }
            x += 6 * sc;
        }
    }
}

uint8_t svc_draw(uint16_t __xdata *refresh_ms)
{
    uint16_t y;
    uint8_t r, plane;

    r = g1_begin(G1_TEMP_DEFAULT, 300);
    if (r)
        return r;
    for (plane = 0; plane < 2; plane++) {       /* 0 = red, 1 = black */
        for (y = 0; y < SVC_H; y++) {
            render_line(y);
            r = g1_write(plane ? m_black : m_red, G1_LINE_BYTES);
            if (r) {
                (void)g1_end(0, 0);             /* powers the co-processor down */
                return r;
            }
        }
    }
    return g1_end(40000u, refresh_ms);
}
