/**
 * @file eco_rx.c
 * @brief Multi-colour ECO chain-code decoder for Ganymede (480 x 800 BWRY)
 *
 * Implements Kim, Kim & Cho (IEEE Access 2021, Documentation/ECO-ESL-ImageCompression.pdf)
 * Figure 6 & Algorithms 1-4, matching ShelfKit-Server/shelfkit/eco.py bit-for-bit:
 *
 *   Header:
 *     alpha-1 (2b) | VarInt(W) | VarInt(H) | most (1-2b) | VarInt(N)
 *     | VarInt(count_0 + 1) .. VarInt(count_{N-1} + 1)
 *   Body:
 *     E(TT_0) .. E(TT_{N-1}) | E(CC_0) .. E(CC_{N-1})
 *
 *   Palette index c = 0..N-1 (white is implicit default):
 *     0 = Black, 1 = Red, 2 = Yellow, 3 = Blue, 4 = Green, 5 = Orange, 6 = Magenta.
 *
 * Supports both single-file native multi-colour ECO (N >= 1 on plane 0) and
 * Europa-style per-plane monochrome ECO (N = 1 on plane 0, 1, 2...).
 */

#include "eco_rx.h"
#include "epd_bwry.h"
#include "shelfmsg.h"

#define ECO_W           480u
#define ECO_H           800u
#define ECO_BITS        ((uint32_t)ECO_W * (uint32_t)ECO_H)  /* 384,000 */
#define ECO_RING        32u                                  /* = RING in eco.py */
#define ECO_BAND_ROWS   16u                                  /* 800 / 16 = 50 bands */
#define ECO_BAND_1BPP   ((ECO_W / 8u) * ECO_BAND_ROWS)       /* 960 B */
#define ECO_BAND_2BPP   ((ECO_W / 4u) * ECO_BAND_ROWS)       /* 1920 B */
#define ECO_BAND_BITS   ((uint32_t)ECO_W * ECO_BAND_ROWS)    /* 7680 pixels */

#define T_A     0u
#define T_B     1u
#define T_C     2u
#define CTX_0   0u
#define CTX_R   1u
#define CTX_X   2u

/* Shared compressed bitstream buffer */
static uint8_t  eco_pool[ECO_POOL_SIZE];
static uint16_t pool_used;
static int8_t   cur_plane;
static uint16_t cur_start;
static uint16_t cur_len;

/* Parsed colour channel descriptor (lightweight: 32 bytes per colour) */
struct eco_chan {
    const uint8_t *buf;
    uint32_t bits;
    uint32_t count;
    uint32_t items_pos;
    uint32_t cc_pos;
    uint8_t  alpha;
    uint8_t  most;
    uint8_t  mtf_p;
    uint8_t  valid;
};

/* Active bit/symbol reader state (only one colour decoded at a time) */
struct eco_rd {
    const uint8_t *buf;
    uint32_t bits;
    uint32_t bit_pos;
    uint8_t  alpha;
    uint8_t  most;
    uint8_t  s_ctx;
    uint32_t s_pend;
    uint8_t  err;
};

static struct eco_chan ec[ECO_MAX_COLOURS];

/* Shared B-item lookback ring (reused per colour inside decode_band) */
static uint32_t ring_pos[ECO_RING];
static uint32_t ring_pend[ECO_RING];
static uint32_t ring_len[ECO_RING];
static uint8_t  ring_ctx[ECO_RING];

/* Compact band scratch buffers (independent of N!) */
static uint8_t  band_1bpp[ECO_BAND_1BPP];
static uint8_t  band_2bpp[ECO_BAND_2BPP];

/* ── Bitstream primitives ──────────────────────────────────────────────── */

static uint8_t get_bit(struct eco_rd *r)
{
    if (r->bit_pos >= r->bits) {
        r->err = 1u;
        return 0u;
    }
    uint8_t b = (uint8_t)(r->buf[r->bit_pos >> 3] & (0x80u >> (r->bit_pos & 7u)));
    r->bit_pos++;
    return b ? 1u : 0u;
}

static uint8_t get_bits(struct eco_rd *r, uint8_t n)
{
    uint8_t out = 0u;
    while (n--) {
        out = (uint8_t)((out << 1) | get_bit(r));
    }
    return out;
}

static uint32_t get_varint(struct eco_rd *r)
{
    uint32_t v = 0u;
    uint8_t last;
    do {
        last = get_bit(r);
        if (v > ((0xFFFFFFFFUL - 16UL) >> r->alpha)) {
            r->err = 1u;
            return 1u;
        }
        v = (v << r->alpha) + (uint32_t)get_bits(r, r->alpha) + 1UL;
    } while (!last && !r->err);
    return v;
}

static uint8_t get_type(struct eco_rd *r)
{
    if (!get_bit(r)) {
        return r->most;
    }
    uint8_t k = get_bit(r);
    if (r->most == T_A) return k ? T_C : T_B;
    if (r->most == T_B) return k ? T_C : T_A;
    return k ? T_B : T_A;
}

static uint8_t get_sym(struct eco_rd *r)
{
    if (r->s_pend) {
        r->s_pend--;
        return 0u;
    }
    uint8_t s;
    if (r->s_ctx == CTX_R) {
        s = (uint8_t)(1u + get_bit(r));
    } else if (r->s_ctx == CTX_0) {
        s = get_bit(r);
        if (s) {
            s = (uint8_t)(1u + get_bit(r));
        }
    } else if (!get_bit(r)) {
        s = 0u;
    } else if (!get_bit(r)) {
        r->s_pend = get_varint(r) + (uint32_t)r->alpha + 2UL;
        r->s_ctx = CTX_R;
        return 0u;
    } else {
        s = (uint8_t)(1u + get_bit(r));
    }
    r->s_ctx = s ? CTX_X : CTX_0;
    return s;
}

/* ── Header parser (supports both N = 1 per-plane and native N >= 1) ───── */

static bool wrong_size;     /* since eco_reset(): a stream was made for another panel */

bool eco_wrong_size(void)
{
    return wrong_size;
}

static bool parse_stream(uint8_t plane, uint16_t start, uint16_t len)
{
    struct eco_rd r;
    r.buf     = &eco_pool[start];
    r.bits    = (uint32_t)len << 3;
    r.bit_pos = 0u;
    r.s_ctx   = CTX_X;
    r.s_pend  = 0u;
    r.err     = 0u;

    r.alpha = (uint8_t)(get_bits(&r, 2u) + 1u);
    uint32_t w = get_varint(&r);
    uint32_t h = get_varint(&r);
    if (r.err) {
        return false;
    }
    if (w != ECO_W || h != ECO_H) {
        wrong_size = true;
        return false;
    }
    if (!get_bit(&r)) {
        r.most = T_A;
    } else {
        r.most = get_bit(&r) ? T_C : T_B;
    }

    uint32_t n_col = get_varint(&r);
    if (r.err || n_col == 0u || n_col > ECO_MAX_COLOURS) {
        return false;
    }
    if (n_col > 1u && plane != 0u) {
        /* Multi-colour ECO stream must arrive on plane 0 */
        return false;
    }

    uint32_t counts[ECO_MAX_COLOURS];
    uint32_t items_pos[ECO_MAX_COLOURS];
    uint32_t cc_syms[ECO_MAX_COLOURS];
    uint32_t cc_pos[ECO_MAX_COLOURS];

    for (uint32_t c = 0; c < n_col; c++) {
        uint32_t v = get_varint(&r);
        if (r.err || v == 0u) {
            return false;
        }
        counts[c] = v - 1UL;
        cc_syms[c] = 0u;
    }

    /* Walk E(TT_0) .. E(TT_{N-1}) to record each table's start and C-symbol count */
    for (uint32_t c = 0; c < n_col && !r.err; c++) {
        items_pos[c] = r.bit_pos;
        for (uint32_t n = 0; n < counts[c] && !r.err; n++) {
            uint8_t t = get_type(&r);
            (void)get_varint(&r);           /* delta_i */
            if (t == T_B) {
                (void)get_varint(&r);       /* delta_n */
            } else if (t == T_C) {
                cc_syms[c] += get_varint(&r); /* length */
            }
        }
    }
    if (r.err) {
        return false;
    }

    /* Locate E(CC_0) .. E(CC_{N-1}); each colour starts fresh with CTX_X / pend=0 */
    for (uint32_t c = 0; c < n_col && !r.err; c++) {
        cc_pos[c] = r.bit_pos;
        if (c + 1u < n_col) {
            r.s_ctx  = CTX_X;
            r.s_pend = 0u;
            for (uint32_t k = 0; k < cc_syms[c] && !r.err; k++) {
                (void)get_sym(&r);
            }
            if (r.s_pend != 0u) {
                r.err = 1u;
            }
        }
    }
    if (r.err) {
        return false;
    }

    if (n_col == 1u) {
        struct eco_chan *ch = &ec[plane];
        ch->buf       = r.buf;
        ch->bits      = r.bits;
        ch->count     = counts[0];
        ch->items_pos = items_pos[0];
        ch->cc_pos    = cc_pos[0];
        ch->alpha     = r.alpha;
        ch->most      = r.most;
        ch->mtf_p     = 0u;
        ch->valid     = 1u;
    } else {
        for (uint32_t c = 0; c < n_col; c++) {
            struct eco_chan *ch = &ec[c];
            ch->buf       = r.buf;
            ch->bits      = r.bits;
            ch->count     = counts[c];
            ch->items_pos = items_pos[c];
            ch->cc_pos    = cc_pos[c];
            ch->alpha     = r.alpha;
            ch->most      = r.most;
            ch->mtf_p     = 0u;
            ch->valid     = 1u;
        }
    }
    return true;
}

/* ── Band decoder for one colour channel (outputs 1 = ink in band_1bpp) ── */

static bool decode_channel_band(struct eco_chan *ch, uint32_t b_start, uint32_t b_end)
{
    uint32_t nbytes = (b_end - b_start) >> 3;

    for (uint32_t i = 0; i < nbytes; i++) {
        band_1bpp[i] = 0u;
    }

    struct eco_rd r;
    r.buf     = ch->buf;
    r.bits    = ch->bits;
    r.alpha   = ch->alpha;
    r.most    = ch->most;
    r.err     = 0u;

    uint32_t t_pos  = ch->items_pos;
    uint32_t c_pos  = ch->cc_pos;
    uint8_t  c_ctx  = CTX_X;
    uint32_t c_pend = 0u;
    uint32_t idx    = 0xFFFFFFFFUL;

    for (uint32_t n = 0; n < ch->count && !r.err; n++) {
        r.bit_pos = t_pos;
        uint8_t t = get_type(&r);
        idx += get_varint(&r);
        if (idx >= b_end) {
            break;
        }
        uint8_t slot = (uint8_t)(n & (ECO_RING - 1u));
        uint32_t cpx = idx;
        if (cpx >= b_start) {
            uint32_t k = cpx - b_start;
            band_1bpp[k >> 3] |= (uint8_t)(0x80u >> (k & 7u));
        }

        if (t == T_A) {
            t_pos = r.bit_pos;
            ring_len[slot] = 0u;
            continue;
        }

        uint32_t len;
        if (t == T_B) {
            uint8_t from = (uint8_t)((n - get_varint(&r)) & (ECO_RING - 1u));
            t_pos = r.bit_pos;
            ring_pos[slot]  = r.bit_pos = ring_pos[from];
            ring_ctx[slot]  = r.s_ctx   = ring_ctx[from];
            ring_pend[slot] = r.s_pend  = ring_pend[from];
            ring_len[slot]  = len       = ring_len[from];
        } else {
            len = get_varint(&r);
            t_pos = r.bit_pos;
            ring_pos[slot]  = r.bit_pos = c_pos;
            ring_ctx[slot]  = r.s_ctx   = c_ctx;
            ring_pend[slot] = r.s_pend  = c_pend;
            ring_len[slot]  = len;
        }

        for (uint32_t i = 0; i < len; i++) {
            uint8_t s = get_sym(&r);
            cpx += ECO_W;
            if (s == 1u)      cpx--;
            else if (s == 2u) cpx++;
            if (cpx >= b_end) {
                if (t == T_C) {
                    for (i++; i < len; i++) {
                        (void)get_sym(&r);
                    }
                }
                break;
            }
            if (cpx >= b_start) {
                uint32_t k = cpx - b_start;
                band_1bpp[k >> 3] |= (uint8_t)(0x80u >> (k & 7u));
            }
        }

        if (t == T_C) {
            c_pos  = r.bit_pos;
            c_ctx  = r.s_ctx;
            c_pend = r.s_pend;
        }
    }

    if (r.err) {
        return false;
    }

    /* Reverse binary MTF in-place: 1 = ink, 0 = background */
    uint8_t mtf = ch->mtf_p;
    for (uint32_t i = 0; i < nbytes; i++) {
        uint8_t in  = band_1bpp[i];
        uint8_t out = 0u;
        for (uint8_t k = 0; k < 8u; k++) {
            if (in & 0x80u) {
                mtf ^= 1u;
            }
            out = (uint8_t)((out << 1) | mtf);
            in <<= 1;
        }
        band_1bpp[i] = out;
    }
    ch->mtf_p = mtf;
    return true;
}

/* Paint a 1bpp ink mask (1 = ink) onto the 2bpp band buffer with `col2` (0..3) */
static void paint_band_2bpp(uint32_t nbytes_1bpp, uint8_t col2)
{
    for (uint32_t bx = 0; bx < nbytes_1bpp; bx++) {
        uint8_t ink = band_1bpp[bx];
        if (!ink) {
            continue;
        }
        uint8_t *dst = &band_2bpp[bx * 2u];
        uint8_t hi = dst[0];
        uint8_t lo = dst[1];
        if (ink & 0x80u) hi = (uint8_t)((hi & 0x3Fu) | (col2 << 6));
        if (ink & 0x40u) hi = (uint8_t)((hi & 0xCFu) | (col2 << 4));
        if (ink & 0x20u) hi = (uint8_t)((hi & 0xF3u) | (col2 << 2));
        if (ink & 0x10u) hi = (uint8_t)((hi & 0xFCu) |  col2);
        if (ink & 0x08u) lo = (uint8_t)((lo & 0x3Fu) | (col2 << 6));
        if (ink & 0x04u) lo = (uint8_t)((lo & 0xCFu) | (col2 << 4));
        if (ink & 0x02u) lo = (uint8_t)((lo & 0xF3u) | (col2 << 2));
        if (ink & 0x01u) lo = (uint8_t)((lo & 0xFCu) |  col2);
        dst[0] = hi;
        dst[1] = lo;
    }
}

/* ── Public API ────────────────────────────────────────────────────────── */

void eco_reset(void)
{
    pool_used = 0u;
    cur_plane = -1;
    cur_start = 0u;
    cur_len   = 0u;
    wrong_size = false;
    for (uint8_t i = 0; i < ECO_MAX_COLOURS; i++) {
        ec[i].valid = 0u;
        ec[i].mtf_p = 0u;
    }
}

bool eco_chunk(uint8_t plane, uint16_t offset, const uint8_t *data, uint8_t len)
{
    if (plane >= ECO_MAX_COLOURS || len == 0u) {
        return false;
    }
    if (cur_plane < 0) {
        if (offset != 0u || ec[plane].valid) {
            return false;
        }
        cur_plane = (int8_t)plane;
        cur_start = pool_used;
        cur_len   = 0u;
    } else if (cur_plane != (int8_t)plane) {
        return false;
    }
    if (offset != cur_len) {
        return false;
    }
    if ((uint32_t)pool_used + (uint32_t)len > ECO_POOL_SIZE) {
        return false;
    }
    for (uint8_t i = 0; i < len; i++) {
        eco_pool[pool_used++] = data[i];
    }
    cur_len = (uint16_t)(cur_len + len);
    return true;
}

bool eco_end_plane(uint8_t plane, uint16_t total_len)
{
    if (plane >= ECO_MAX_COLOURS || cur_plane != (int8_t)plane) {
        return false;
    }
    cur_plane = -1;
    if (total_len == 0u || cur_len != total_len) {
        return false;
    }
    return parse_stream(plane, cur_start, cur_len);
}

bool eco_has_planes(void)
{
    for (uint8_t i = 0; i < ECO_MAX_COLOURS; i++) {
        if (ec[i].valid) {
            return true;
        }
    }
    return false;
}

bool eco_decode_bwry(void)
{
    if (!eco_has_planes()) {
        return false;
    }

    /* Reset running reverse-MTF state for all active channels */
    for (uint8_t c = 0; c < ECO_MAX_COLOURS; c++) {
        ec[c].mtf_p = 0u;
    }

    /* Paint order for BWRY: Black (0) -> Yellow (2) -> Red (1) gives red > yellow > black > white
     * if non-mutually-exclusive per-plane streams are sent; mutually-exclusive native
     * multi-colour ECO streams never overlap so paint order is identical. */
    static const uint8_t paint_chan[3] = { SM_PLANE_BW, SM_PLANE_YELLOW, SM_PLANE_RED };
    static const uint8_t paint_col[3]  = { EPD_COL_BLACK, EPD_COL_YELLOW, EPD_COL_RED };

    for (uint32_t b_start = 0; b_start < ECO_BITS; b_start += ECO_BAND_BITS) {
        uint32_t b_end = b_start + ECO_BAND_BITS;
        if (b_end > ECO_BITS) {
            b_end = ECO_BITS;
        }
        uint32_t nbytes_1bpp = (b_end - b_start) >> 3;
        uint32_t nbytes_2bpp = nbytes_1bpp * 2u;

        /* Default background = WHITE (01 01 01 01 = 0x55) */
        for (uint32_t i = 0; i < nbytes_2bpp; i++) {
            band_2bpp[i] = 0x55u;
        }

        for (uint8_t p = 0; p < 3u; p++) {
            uint8_t ch = paint_chan[p];
            if (!ec[ch].valid) {
                continue;
            }
            if (!decode_channel_band(&ec[ch], b_start, b_end)) {
                return false;
            }
            paint_band_2bpp(nbytes_1bpp, paint_col[p]);
        }

        epd_stream_write(band_2bpp, nbytes_2bpp);
    }
    return true;
}
