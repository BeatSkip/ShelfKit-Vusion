/**
 * @file svc.c
 * @brief 800x480 4-colour BWRY ShelfKit service screen rendered on the fly
 *
 * Landscape coordinate system (lx = 0..799 left-to-right, ly = 0..479 top-to-bottom)
 * mapped onto the panel's native 480x800 scan (swapXY + mirrorX so upright with the
 * ribbon cable at the bottom: lx = y_native, ly = 479 - x_native).
 */

#include <libmftypes.h>
#include "svc.h"
#include "shelfver.h"
#include <stdint.h>

/* 5x7 bitmap font (ASCII 0x20..0x5F), columns, bit 0 = top */
static const uint8_t font5x7[64][5] = {
    {0,0,0,0,0},{0,0,0x5F,0,0},{0},{0},{0},{0},{0},{0},{0},{0},{0},{0},{0},
    {0x08,0x08,0x08,0x08,0x08},{0,0x60,0x60,0,0},{0x20,0x10,0x08,0x04,0x02},
    {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},
    {0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},
    {0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},{0x36,0x49,0x49,0x49,0x36},
    {0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0},{0},
    {0x14,0x14,0x14,0x14,0x14},{0},{0},{0},
    {0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},
    {0x3E,0x41,0x49,0x49,0x7A},{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},{0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0},{0},{0},{0},
    {0x40,0x40,0x40,0x40,0x40}
};

static char line_node[28];
static char line_fw[32];
static char line_radio[32];
static char line_pwr[32];
static char line_state[32];

static char *put_str(char *p, const char *s)
{
    while (*s) *p++ = *s++;
    *p = 0;
    return p;
}

static char *put_hex(char *p, uint16_t v, uint8_t digits)
{
    static const char hx[] = "0123456789ABCDEF";
    for (int i = (int)digits - 1; i >= 0; i--) {
        p[i] = hx[v & 0xFu];
        v >>= 4;
    }
    p[digits] = 0;
    return p + digits;
}

static char *put_dec(char *p, uint32_t v)
{
    char tmp[10];
    uint8_t n = 0u;
    do {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v);
    while (n) *p++ = tmp[--n];
    *p = 0;
    return p;
}

static bool text_hit(uint16_t lx, uint16_t ly, uint16_t tx, uint16_t ty, uint8_t sc, const char *s)
{
    if (lx < tx || ly < ty || ly >= (uint16_t)(ty + 7u * sc)) {
        return false;
    }
    uint16_t dx = (uint16_t)(lx - tx);
    uint16_t cell = (uint16_t)(6u * sc);
    uint16_t idx = dx / cell;
    uint16_t sub = dx % cell;
    if (sub >= (uint16_t)(5u * sc)) {
        return false;
    }
    uint16_t ci = 0u;
    while (s[ci] && ci < idx) ci++;
    if (!s[ci]) {
        return false;
    }
    char ch = s[ci];
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
    if (ch < 0x20 || ch > 0x5F) return false;
    uint8_t gx = (uint8_t)(sub / sc);
    uint8_t gy = (uint8_t)((ly - ty) / sc);
    return (font5x7[(uint8_t)(ch - 0x20)][gx] & (1u << gy)) != 0u;
}

static uint8_t pixel_at(uint16_t lx, uint16_t ly)
{
    /* Outer 4 px black border */
    if (lx < 4u || lx >= 796u || ly < 4u || ly >= 476u) {
        return EPD_COL_BLACK;
    }
    /* Top dark header bar (y = 4..65) with yellow accent rule (y = 66..71) */
    if (ly < 66u) {
        if (lx >= 706u && lx < 782u && ly >= 16u && ly < 50u) {
            if (text_hit(lx, ly, 718u, 26u, 2u, "0X13")) return EPD_COL_WHITE;
            return EPD_COL_RED;
        }
        if (text_hit(lx, ly, 22u, 20u, 4u, "SHELFKIT")) return EPD_COL_YELLOW;
        if (text_hit(lx, ly, 536u, 16u, 3u, "GANYMEDE")) return EPD_COL_WHITE;
        if (text_hit(lx, ly, 548u, 44u, 2u, "JUPITER"))  return EPD_COL_YELLOW;
        return EPD_COL_BLACK;
    }
    if (ly < 72u) {
        return EPD_COL_YELLOW;
    }

    /* Footer divider (y = 418..419) + 4-colour B/W/Y/R swatches */
    if (ly >= 418u && ly < 420u) {
        return EPD_COL_BLACK;
    }
    if (ly >= 420u) {
        if (ly >= 432u && ly < 464u && lx >= 20u && lx < 204u) {
            uint16_t rel = (uint16_t)(lx - 20u);
            uint16_t q = rel / 46u;
            uint16_t in = rel % 46u;
            if (in < 40u) {
                if (q == 0u) return EPD_COL_BLACK;
                if (q == 1u) {
                    if (in < 2u || in >= 38u || ly < 434u || ly >= 462u) return EPD_COL_BLACK;
                    return EPD_COL_WHITE;
                }
                if (q == 2u) {
                    if (in < 2u || in >= 38u || ly < 434u || ly >= 462u) return EPD_COL_BLACK;
                    return EPD_COL_YELLOW;
                }
                if (q == 3u) return EPD_COL_RED;
            }
        }
        if (text_hit(lx, ly, 214u, 441u, 2u, "B/W/Y/R")) return EPD_COL_BLACK;
        if (text_hit(lx, ly, 560u, 441u, 2u, "BOOT SCREEN")) return EPD_COL_BLACK;
        return EPD_COL_WHITE;
    }

    /* Vertical split at x = 330..331 */
    if (lx >= 330u && lx < 332u) {
        return EPD_COL_BLACK;
    }

    /* Left column: Procedural Jupiter + Great Red Spot + Ganymede orbital emblem */
    if (lx < 330u) {
        if (text_hit(lx, ly, 22u, 82u, 2u, "JUPITER")) return EPD_COL_BLACK;

        /* Active moon Ganymede (red ring + yellow core) at (252, 166) */
        int32_t mdx = (int32_t)lx - 252;
        int32_t mdy = (int32_t)ly - 166;
        int32_t mr2 = mdx * mdx + mdy * mdy;
        if (mr2 <= 49)  return EPD_COL_YELLOW;
        if (mr2 <= 169) return EPD_COL_RED;
        if (mr2 <= 225) return EPD_COL_WHITE;
        if (mr2 <= 289) return EPD_COL_RED;

        /* Ganymede callout tag */
        if (lx >= 251u && lx <= 253u && ly >= 183u && ly < 204u) return EPD_COL_RED;
        if (lx >= 192u && lx < 312u && ly >= 204u && ly < 228u) {
            if (text_hit(lx, ly, 204u, 209u, 2u, "GANYMEDE")) return EPD_COL_WHITE;
            return EPD_COL_RED;
        }

        /* Jupiter disk centered at (154, 174), radius 40 */
        int32_t dx = (int32_t)lx - 154;
        int32_t dy = (int32_t)ly - 174;
        int32_t r2 = dx * dx + dy * dy;
        if (r2 <= 1600) {
            /* Great Red Spot at (168, 184) */
            int32_t gx = (int32_t)lx - 168;
            int32_t gy = (int32_t)ly - 184;
            if (gx * gx * 4 + gy * gy * 9 <= 400) return EPD_COL_RED;
            if (r2 >= 1369) return EPD_COL_BLACK; /* crisp 3px rim */
            if (dy >= -26 && dy < -18) return EPD_COL_WHITE;
            if (dy >= -8  && dy <   2) return EPD_COL_YELLOW;
            if (dy >=  10 && dy <  18) return EPD_COL_WHITE;
            if (dy >=  23 && dy <  30) return EPD_COL_YELLOW;
            return EPD_COL_BLACK;
        }

        /* Orbital ellipses centered at (154, 174) */
        int32_t ex = dx;
        int32_t ey = dy + (dx / 5); /* gentle -11 deg tilt */
        int32_t e_gan = ex * ex + ey * ey * 9;
        if (e_gan >= 9600 && e_gan <= 10800) return EPD_COL_BLACK;
        if (e_gan >= 15800 && e_gan <= 16600 && ((lx + ly) & 4u)) return EPD_COL_BLACK;

        /* Horizontal rule + Wireless ID */
        if (ly >= 268u && ly < 270u && lx >= 18u && lx < 312u) return EPD_COL_BLACK;
        if (text_hit(lx, ly, 92u, 282u, 2u, "WIRELESS ID")) return EPD_COL_BLACK;
        if (text_hit(lx, ly, 42u, 314u, 4u, line_node)) return EPD_COL_BLACK;
        /* Yellow status bar */
        if (lx >= 18u && lx < 312u && ly >= 368u && ly < 404u) {
            if (lx < 20u || lx >= 310u || ly < 370u || ly >= 402u) return EPD_COL_BLACK;
            if (text_hit(lx, ly, 32u, 380u, 2u, line_state)) return EPD_COL_BLACK;
            return EPD_COL_YELLOW;
        }
        return EPD_COL_WHITE;
    }

    /* Right column: hardware spec bar + telemetry lines */
    if (lx >= 350u && lx < 780u && ly >= 88u && ly < 120u) {
        if (text_hit(lx, ly, 362u, 97u, 2u, "7.4 BWRY  800X480  EFR32FG22")) return EPD_COL_WHITE;
        return EPD_COL_BLACK;
    }
    if (text_hit(lx, ly, 356u, 152u, 3u, line_fw))    return EPD_COL_BLACK;
    if (text_hit(lx, ly, 356u, 204u, 3u, line_radio)) return EPD_COL_BLACK;
    if (text_hit(lx, ly, 356u, 256u, 3u, line_pwr))   return EPD_COL_BLACK;
    if (text_hit(lx, ly, 356u, 316u, 2u, "W25Q80 1MB   NTAG I2C   OTA READY")) return EPD_COL_RED;

    return EPD_COL_WHITE;
}

static void svc_row(uint16_t y_native, uint8_t row[120])
{
    uint16_t lx = y_native;
    for (uint16_t b = 0; b < 120u; b++) {
        uint8_t packed = 0u;
        for (uint8_t s = 0; s < 4u; s++) {
            uint16_t x_native = (uint16_t)(b * 4u + s);
            uint16_t ly = (uint16_t)(479u - x_native);
            packed = (uint8_t)((packed << 2) | (pixel_at(lx, ly) & 3u));
        }
        row[b] = packed;
    }
}

bool svc_draw(const struct svc_params *p, struct epd_info *out)
{
    char *s;
    s = put_str(line_node, "NODE ");
    s = put_hex(s, p->node_id, 4u);
    s = put_str(s, "   NET ");
    (void)put_hex(s, p->net_id, 2u);

    s = put_str(line_fw, "FW ");
    s = put_dec(s, SHELF_FW_MAJOR);
    *s++ = '.';
    s = put_dec(s, SHELF_FW_MINOR);
    *s++ = '.';
    s = put_dec(s, SHELF_FW_PATCH);
    *s++ = '-';
    (void)put_dec(s, SHELF_FW_BUILD);

    uint16_t mhz = (uint16_t)(2405u + 5u * (p->channel - 11u));
    s = put_str(line_radio, "802.15.4 CH");
    s = put_dec(s, p->channel);
    *s++ = ' ';
    s = put_dec(s, mhz);
    (void)put_str(s, "MHZ");

    s = put_str(line_pwr, "VDD ");
    s = put_dec(s, p->vdd_mv / 1000u);
    *s++ = '.';
    uint16_t frac = (uint16_t)((p->vdd_mv % 1000u) / 10u);
    if (frac < 10u) *s++ = '0';
    s = put_dec(s, frac);
    s = put_str(s, "V   TEMP ");
    int16_t tc = p->temp_dc / 10;
    if (tc < 0) { *s++ = '-'; tc = (int16_t)-tc; }
    s = put_dec(s, (uint32_t)tc);
    (void)put_str(s, "C");

    (void)put_str(line_state, p->state ? p->state : "READY");

    int8_t temp_c = (int8_t)(p->temp_dc / 10);
    if (temp_c < 0 || temp_c > 50) {
        temp_c = 25;
    }
    return epd_refresh_stream(svc_row, temp_c, out);
}
