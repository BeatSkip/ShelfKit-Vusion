"""ECO image compression for the tags' e-paper panels.

Implements the ECO scheme of Kim, Kim & Cho, "Image Compression Using Chain Coding for
Electronic Shelf Labels (ESL) Systems", IEEE Access 9 (2021) 8497-8508
(Documentation/ECO-ESL-ImageCompression.pdf), for any panel size and any number of
ink colours (ColorPaletteSize N >= 1, white the implicit background):

  1. per colour, binary move-to-front transform: a pixel becomes 1 where that ink
     starts or stops (raster order), so solid areas turn into their outlines;
  2. downward-direction chain code (Algorithm 2): every 1 starts a chain that walks
     down (0), down-left (1) or down-right (2);
  3. the chain table is transformed: delta-i between chain starts, item types
     A (no code), B (same code as an earlier item, delta-n back), C (own code, Length);
  4. bitstream (Fig. 6): alpha-sized VarInts (bijective base 2^alpha, Fig. 7 /
     Table 4), type codes (Table 2), and the concatenated C codes with the context
     code of Table 8, runs of more than Rmin = alpha + 3 zeros abbreviated as
     R + VarInt(run - Rmin).

File layout, bit for bit (ShelfKit-Firmware/jupiter/europa/src/eco_rx.c for N = 1,
jupiter/ganymede/src/eco_rx.c for N >= 1):

    header  alpha-1 (2 bits) | VarInt(W) | VarInt(H) | most (type code of the most
            frequent item type over all N tables, tie A > B > C) | VarInt(N)
            | VarInt(len(items_0) + 1) .. VarInt(len(items_{N-1}) + 1)
    body    E(TT_0) .. E(TT_{N-1}) | E(CC_0) .. E(CC_{N-1}) | zero pad to a byte

Each colour has its own delta-i origin, its own B look-back ring and its own chain
code stream, whose Table 8 context starts afresh (so a zero run never crosses into
the next colour). Palette order c = 0..N-1 (Table 3, SM_PLANE_* in shelfmsg.h):
black, red, yellow, blue, green, orange, magenta.

Europa (2.6" BWR, 152x296) sends every plane as its own N = 1 file: compress() and
decode() below are that format, byte for byte as before. Ganymede (7.4" BWRY,
480x800) takes one native N = 3 file [black, red, yellow]: compress_bwry() /
decode_bwry().

Two limits of the tags, kept here:
  * a B item refers back at most RING items (the tag keeps a ring of that size);
  * the tag rebuilds the image in bands and re-runs the decoder per band, so it never
    holds the whole frame. The decoders below follow the tags' algorithm exactly,
    band by band, so a round trip here is a test of what a tag will do with the bytes.
"""

from __future__ import annotations

import re
from itertools import accumulate
from operator import xor
from typing import Sequence

W, H = 152, 296                 # Europa's RAM layout: 19 bytes per row, MSB first
PLANE_BYTES = W * H // 8        # 5624
RING = 32                       # B look-back, = ECO_RING in eco_rx.c
BAND_BYTES = 760                # = ECO_BAND_BYTES in Europa's eco_rx.c (40 rows)

BWRY_W, BWRY_H = 480, 800       # Ganymede's native scan
BWRY_FRAME_BYTES = BWRY_W * BWRY_H // 4     # 96,000: 2bpp, 4 pixels per byte, MSB first
BWRY_BAND_ROWS = 16             # = ECO_BAND_ROWS in Ganymede's eco_rx.c

PALETTE = ("black", "red", "yellow", "blue", "green", "orange", "magenta")
# Ganymede's 2bpp codes (epd_bwry.h): black 00, white 01, yellow 10, red 11
BWRY_BLACK, BWRY_WHITE, BWRY_YELLOW, BWRY_RED = 0, 1, 2, 3
BWRY_CHANNELS = (BWRY_BLACK, BWRY_RED, BWRY_YELLOW)     # palette 0, 1, 2 -> panel code
BWRY_PAINT = (0, 2, 1)          # the tag paints black, yellow, red (red wins an overlap)

_TYPE_ORDER = "ABC"
_A, _B, _C = 0, 1, 2
_CTX_0, _CTX_R, _CTX_X = 0, 1, 2
_DELTA = (0, -1, 1)             # chain step after +W: down, down-left, down-right


# ── bit packing helpers ──────────────────────────────────────────────────────

_BIT_TABLES = [bytes((b >> (7 - k)) & 1 for b in range(256)) for k in range(8)]
_BIT_TABLES_INV = [bytes(1 - ((b >> (7 - k)) & 1) for b in range(256)) for k in range(8)]
_2BPP_TABLES = [bytes((b >> (6 - 2 * k)) & 3 for b in range(256)) for k in range(4)]
_NONZERO = bytes([0] + [1] * 255)
_INVERT = bytes(255 - b for b in range(256))


def _unpack_bits(data: bytes, n: int, invert: bool = False) -> bytearray:
    """Packed MSB-first bits -> one byte (0/1) per pixel, the first n pixels."""
    data = bytes(data)
    out = bytearray(len(data) * 8)
    tables = _BIT_TABLES_INV if invert else _BIT_TABLES
    for k in range(8):
        out[k::8] = data.translate(tables[k])
    del out[n:]
    return out


def _pack_bits(px) -> bytes:
    """One byte (0/1) per pixel -> packed MSB first, the last byte zero-padded."""
    px = bytes(px) + bytes(-len(px) % 8)
    nb = len(px) // 8
    acc = 0
    for k in range(8):
        acc |= int.from_bytes(px[k::8], "big") << (7 - k)
    return acc.to_bytes(nb, "big")


def _unpack_2bpp(frame: bytes, n: int) -> bytearray:
    frame = bytes(frame)
    out = bytearray(len(frame) * 4)
    for k in range(4):
        out[k::4] = frame.translate(_2BPP_TABLES[k])
    del out[n:]
    return out


def _pack_2bpp(codes) -> bytes:
    codes = bytes(codes) + bytes(-len(codes) % 4)
    nb = len(codes) // 4
    acc = 0
    for k in range(4):
        acc |= int.from_bytes(codes[k::4], "big") << (6 - 2 * k)
    return acc.to_bytes(nb, "big")


# ── bit writer ───────────────────────────────────────────────────────────────

_VARINT_CACHE: dict[tuple[int, int], str] = {}


def _varint_bits(value: int, alpha: int) -> str:
    key = (value, alpha)
    s = _VARINT_CACHE.get(key)
    if s is not None:
        return s
    if value < 1:
        raise ValueError("ECO VarInts are 1 or more")
    base = 1 << alpha
    digits = []
    v = value
    while v > 0:
        d = (v - 1) % base + 1
        digits.append(d)
        v = (v - d) // base
    digits.reverse()
    last = len(digits) - 1
    s = "".join(("1" if i == last else "0") + format(d - 1, f"0{alpha}b")
                for i, d in enumerate(digits))
    if value < 4096:
        _VARINT_CACHE[key] = s
    return s


class _BitWriter:
    def __init__(self) -> None:
        self.parts: list[str] = []

    def put(self, value: int, n: int) -> None:
        if n:
            self.parts.append(format(value, f"0{n}b"))

    def code(self, s: str) -> None:
        self.parts.append(s)

    def varint(self, value: int, alpha: int) -> None:
        self.parts.append(_varint_bits(value, alpha))

    def tobytes(self) -> bytes:
        s = "".join(self.parts)
        s += "0" * (-len(s) % 8)
        return int(s, 2).to_bytes(len(s) // 8, "big") if s else b""


# ── compression ──────────────────────────────────────────────────────────────

def _membership(plane: bytes) -> bytearray:
    """1 = ink. Europa's planes use 0 = ink (black in BW, red in RED)."""
    return _unpack_bits(plane, len(plane) * 8, invert=True)


def _mtf(m) -> bytearray:
    """Binary move-to-front: each pixel XOR the one before it (the first XOR 0)."""
    n = len(m)
    if not n:
        return bytearray()
    x = int.from_bytes(bytes(m), "big")
    return bytearray((x ^ (x >> 8)).to_bytes(n, "big"))


def _chains(b, w: int = W) -> list[tuple[int, str]]:
    """Algorithm 2, verbatim (index arithmetic included)."""
    b = bytearray(b)
    n = len(b)
    table = []
    find = b.find
    i = find(1)
    while i != -1:
        b[i] = 0
        code = []
        j = i
        while j < n:
            k = j + w
            if k < n and b[k]:
                b[k] = 0; code.append("0"); j = k
            elif k - 1 < n and b[k - 1]:
                b[k - 1] = 0; code.append("1"); j = k - 1
            elif k + 1 < n and b[k + 1]:
                b[k + 1] = 0; code.append("2"); j = k + 1
            else:
                break
        table.append((i, "".join(code)))
        i = find(1, i + 1)
    return table


def _items(table):
    """Table 6/7: (type, delta-i, delta-n or Length or None) per chain, plus the C codes.

    A B item points at the most recent earlier chain with the same code, if that is
    at most RING items back."""
    items, cc = [], []
    last: dict[str, int] = {}
    prev_i = None
    for n, (i, code) in enumerate(table):
        di = i + 1 if prev_i is None else i - prev_i
        prev_i = i
        if not code:
            items.append(("A", di, None))
            continue
        m = last.get(code)
        if m is not None and n - m <= RING:
            items.append(("B", di, n - m))
        else:
            items.append(("C", di, len(code)))
            cc.append(code)
        last[code] = n
    return items, "".join(cc)


def _type_codes(most: str) -> dict[str, str]:
    others = [t for t in _TYPE_ORDER if t != most]
    return {most: "0", others[0]: "10", others[1]: "11"}


_NOT_ZERO = re.compile("[^0]")
_CC_AFTER_0 = {"0": "0", "1": "10", "2": "11"}
_CC_AFTER_R = {"1": "0", "2": "1"}              # a 0 cannot follow a maximal run
_CC_OTHER = {"0": "0", "1": "110", "2": "111"}


def _encode_cc(w: _BitWriter, cc: str, alpha: int) -> None:
    """Table 8, with runs of more than Rmin zeros as R + VarInt(run - Rmin).
    The context starts afresh: call once per colour."""
    rmin = alpha + 3
    prev = "other"
    parts = w.parts
    i, n = 0, len(cc)
    search = _NOT_ZERO.search
    while i < n:
        s = cc[i]
        if s == "0" and prev == "other":
            m = search(cc, i)
            run = (m.start() if m else n) - i
            if run > rmin:
                parts.append("10")
                parts.append(_varint_bits(run - rmin, alpha))
                prev = "R"
                i += run
                continue
        if prev == "0":
            parts.append(_CC_AFTER_0[s])
        elif prev == "R":
            parts.append(_CC_AFTER_R[s])
        else:
            parts.append(_CC_OTHER[s])
        prev = "0" if s == "0" else "other"
        i += 1


def _encode(tables, alpha: int, w_px: int = W, h_px: int = H) -> bytes:
    """tables: [(items, cc)] per colour, palette order."""
    w = _BitWriter()
    w.put(alpha - 1, 2)                                  # Table 1
    w.varint(w_px, alpha)
    w.varint(h_px, alpha)
    counts = {t: 0 for t in _TYPE_ORDER}
    for items, _ in tables:
        for it in items:
            counts[it[0]] += 1
    most = max(_TYPE_ORDER, key=lambda t: (counts[t], -_TYPE_ORDER.index(t)))
    w.code({"A": "0", "B": "10", "C": "11"}[most])       # Table 2
    w.varint(len(tables), alpha)                         # ColorPaletteSize N
    for items, _ in tables:
        w.varint(len(items) + 1, alpha)                  # table size + 1, per colour
    tc = _type_codes(most)
    for items, _ in tables:
        for kind, di, extra in items:
            w.code(tc[kind])
            w.varint(di, alpha)
            if extra is not None:
                w.varint(extra, alpha)
    for _, cc in tables:
        _encode_cc(w, cc, alpha)
    return w.tobytes()


def _smallest(tables, w_px: int, h_px: int) -> bytes:
    return min((_encode(tables, a, w_px, h_px) for a in (1, 2, 3, 4)), key=len)


def compress(plane: bytes) -> bytes:
    """One Europa plane (PLANE_BYTES, 0 = ink) -> the smallest N = 1 ECO file over
    alpha = 1..4."""
    if len(plane) != PLANE_BYTES:
        raise ValueError(f"a plane is {PLANE_BYTES} bytes, got {len(plane)}")
    return _smallest([_items(_chains(_mtf(_membership(plane)), W))], W, H)


def _mask_pixels(mask, n: int) -> bytearray:
    """A colour mask -> one byte per pixel, 1 = ink. Takes one value per pixel
    (non-zero = ink) or the pixels packed MSB first (1 = ink, ceil(n / 8) bytes)."""
    if len(mask) == n:
        if isinstance(mask, (bytes, bytearray, memoryview)):
            return bytearray(bytes(mask).translate(_NONZERO))
        return bytearray(1 if v else 0 for v in mask)
    if len(mask) == (n + 7) // 8:
        return _unpack_bits(bytes(mask), n)
    raise ValueError(f"a {n}-pixel mask is {n} values or {(n + 7) // 8} packed bytes, "
                     f"got {len(mask)}")


def compress_multicolor(masks: Sequence, w: int, h: int) -> bytes:
    """N colour masks (palette order, see PALETTE; white is where no mask has ink)
    -> the smallest N-colour ECO file over alpha = 1..4. Masks should not overlap:
    a tag paints them in its own order."""
    if not masks:
        raise ValueError("ECO needs at least one colour")
    if w < 1 or h < 1:
        raise ValueError("ECO panels are at least 1x1")
    n = w * h
    tables = [_items(_chains(_mtf(_mask_pixels(m, n)), w)) for m in masks]
    return _smallest(tables, w, h)


def compress_indexed(pixels, w: int, h: int, n_colours: int) -> bytes:
    """One value per pixel: 0 = white, 1..n_colours = palette colour 0..n_colours-1."""
    n = w * h
    if len(pixels) != n:
        raise ValueError(f"{w}x{h} needs {n} pixels, got {len(pixels)}")
    if not 1 <= n_colours <= 255:
        raise ValueError("n_colours is 1..255")
    px = bytes(pixels)
    if max(px, default=0) > n_colours:
        raise ValueError(f"a pixel value is above n_colours = {n_colours}")
    masks = []
    for c in range(1, n_colours + 1):
        table = bytearray(256)
        table[c] = 1
        masks.append(px.translate(table))
    return compress_multicolor(masks, w, h)


def bwry_codes(frame_2bpp: bytes, w: int = BWRY_W, h: int = BWRY_H) -> bytearray:
    """A packed 2bpp frame -> one panel code (0..3) per pixel."""
    if (w * h) % 4 or len(frame_2bpp) != w * h // 4:
        raise ValueError(f"a {w}x{h} 2bpp frame is {w * h // 4} bytes, got {len(frame_2bpp)}")
    return _unpack_2bpp(frame_2bpp, w * h)


def compress_bwry(frame_2bpp: bytes, w: int = BWRY_W, h: int = BWRY_H) -> bytes:
    """Ganymede's native 2bpp frame (96,000 bytes, png2epd.to_bwry_frame, or the two
    to_bwry_planes halves joined) -> one N = 3 ECO file [black, red, yellow]."""
    codes = bytes(bwry_codes(frame_2bpp, w, h))
    masks = []
    for code in BWRY_CHANNELS:
        table = bytearray(256)
        table[code] = 1
        masks.append(codes.translate(table))
    return compress_multicolor(masks, w, h)


# ── decompression: the tags' algorithm (eco_rx.c), band by band ──────────────

def _bitstring(data: bytes) -> str:
    if not data:
        return ""
    return bin(int.from_bytes(data, "big"))[2:].zfill(len(data) * 8)


def _varint(s: str, pos: int, alpha: int) -> tuple[int, int]:
    v = 0
    ns = len(s)
    while True:
        e = pos + 1 + alpha
        if e > ns:
            raise ValueError("truncated ECO stream")
        v = (v << alpha) + int(s[pos + 1:e], 2) + 1
        if s[pos] == "1":
            return v, e
        pos = e


def _others(most: int) -> tuple[int, int]:
    return {_A: (_B, _C), _B: (_A, _C), _C: (_A, _B)}[most]


def _sym(s: str, pos: int, ctx: int, pend: int, alpha: int):
    """get_sym(): one chain-code symbol -> (sym, pos, ctx, pend)."""
    if pend:
        return 0, pos, ctx, pend - 1
    if ctx == _CTX_R:
        sym = 1 + (s[pos] == "1"); pos += 1
    elif ctx == _CTX_0:
        if s[pos] == "0":
            sym = 0; pos += 1
        else:
            sym = 1 + (s[pos + 1] == "1"); pos += 2
    elif s[pos] == "0":
        sym = 0; pos += 1
    elif s[pos + 1] == "0":                              # "10" = R
        v, pos = _varint(s, pos + 2, alpha)
        return 0, pos, _CTX_R, v + alpha + 2
    else:
        sym = 1 + (s[pos + 2] == "1"); pos += 3
    return sym, pos, (_CTX_X if sym else _CTX_0), 0


class _Channel:
    __slots__ = ("count", "items_pos", "cc_pos", "mtf_p")

    def __init__(self, count, items_pos, cc_pos):
        self.count, self.items_pos, self.cc_pos, self.mtf_p = count, items_pos, cc_pos, 0


def _parse(data: bytes):
    """parse_stream(): header, then walk the item tables and chain codes to find where
    every colour's table and chain code start. -> (s, alpha, w, h, most, channels)."""
    s = _bitstring(bytes(data))
    try:
        if len(s) < 2:
            raise ValueError("truncated ECO stream")
        alpha = int(s[:2], 2) + 1
        w, pos = _varint(s, 2, alpha)
        h, pos = _varint(s, pos, alpha)
        if s[pos] == "0":
            most, pos = _A, pos + 1
        else:
            most, pos = (_C if s[pos + 1] == "1" else _B), pos + 2
        n_col, pos = _varint(s, pos, alpha)
        counts = []
        for _ in range(n_col):
            v, pos = _varint(s, pos, alpha)
            counts.append(v - 1)
        others = _others(most)
        items_pos, cc_syms = [], []
        for c in range(n_col):
            items_pos.append(pos)
            syms = 0
            for _ in range(counts[c]):
                if s[pos] == "0":
                    t, pos = most, pos + 1
                else:
                    t, pos = others[s[pos + 1] == "1"], pos + 2
                _, pos = _varint(s, pos, alpha)                  # delta-i
                if t == _B:
                    _, pos = _varint(s, pos, alpha)              # delta-n
                elif t == _C:
                    length, pos = _varint(s, pos, alpha)
                    syms += length
            cc_syms.append(syms)
        cc_pos = []
        for c in range(n_col):
            cc_pos.append(pos)
            if c + 1 < n_col:                    # each colour's chain code starts afresh
                ctx, pend = _CTX_X, 0
                k, total = 0, cc_syms[c]
                while k < total:
                    if pend:
                        skip = min(pend, total - k)
                        pend -= skip
                        k += skip
                        continue
                    _, pos, ctx, pend = _sym(s, pos, ctx, pend, alpha)
                    k += 1
                if pend:
                    raise ValueError(f"colour {c}'s zero run runs into the next colour")
    except IndexError:
        raise ValueError("truncated ECO stream") from None
    if n_col < 1:
        raise ValueError("palette size must be 1 or more")
    chans = [_Channel(counts[c], items_pos[c], cc_pos[c]) for c in range(n_col)]
    return s, alpha, w, h, most, chans


def _decode_channel_band(s, alpha, w, most, others, ch: _Channel, b_start, b_end,
                         band: bytearray) -> None:
    """decode_channel_band(): set 1 where a chain passes through [b_start, b_end),
    then reverse the MTF in place (1 = ink), carrying ch.mtf_p to the next band."""
    ring_pos = [0] * RING
    ring_ctx = [0] * RING
    ring_pend = [0] * RING
    ring_len = [0] * RING
    t_pos = ch.items_pos
    c_pos, c_ctx, c_pend = ch.cc_pos, _CTX_X, 0
    idx = -1
    for n in range(ch.count):
        pos = t_pos
        if s[pos] == "0":
            t, pos = most, pos + 1
        else:
            t, pos = others[s[pos + 1] == "1"], pos + 2
        di, pos = _varint(s, pos, alpha)
        idx += di
        if idx >= b_end:
            break                                        # later chains start lower down
        slot = n & (RING - 1)
        if idx >= b_start:
            band[idx - b_start] = 1
        if t == _A:
            t_pos = pos
            ring_len[slot] = 0
            continue
        if t == _B:
            dn, pos = _varint(s, pos, alpha)
            t_pos = pos
            frm = (n - dn) & (RING - 1)
            rpos = ring_pos[slot] = ring_pos[frm]
            rctx = ring_ctx[slot] = ring_ctx[frm]
            rpend = ring_pend[slot] = ring_pend[frm]
            length = ring_len[slot] = ring_len[frm]
        else:
            length, pos = _varint(s, pos, alpha)
            t_pos = pos
            rpos = ring_pos[slot] = c_pos
            rctx = ring_ctx[slot] = c_ctx
            rpend = ring_pend[slot] = c_pend
            ring_len[slot] = length
        cpx = idx
        i = 0
        while i < length:
            # get_sym(), inlined
            if rpend:
                rpend -= 1
                sym = 0
            elif rctx == _CTX_R:
                sym = 1 + (s[rpos] == "1"); rpos += 1
                rctx = _CTX_X
            elif rctx == _CTX_0:
                if s[rpos] == "0":
                    sym = 0; rpos += 1
                else:
                    sym = 1 + (s[rpos + 1] == "1"); rpos += 2
                    rctx = _CTX_X
            elif s[rpos] == "0":
                sym = 0; rpos += 1
                rctx = _CTX_0
            elif s[rpos + 1] == "0":
                v, rpos = _varint(s, rpos + 2, alpha)
                rpend = v + alpha + 2
                rctx = _CTX_R
                sym = 0
            else:
                sym = 1 + (s[rpos + 2] == "1"); rpos += 3
            cpx += w + _DELTA[sym]
            if cpx >= b_end:
                if t == _C:                              # the shared stream must stay in step
                    i += 1
                    while i < length:
                        if rpend:
                            skip = min(rpend, length - i)
                            rpend -= skip
                            i += skip
                            continue
                        _, rpos, rctx, rpend = _sym(s, rpos, rctx, rpend, alpha)
                        i += 1
                break
            if cpx >= b_start:
                band[cpx - b_start] = 1
            i += 1
        if t == _C:
            c_pos, c_ctx, c_pend = rpos, rctx, rpend
    # reverse binary MTF, 1 = ink
    acc = list(accumulate(band, xor, initial=ch.mtf_p))
    ch.mtf_p = acc[-1]
    band[:] = bytes(acc[1:])


def _decode_pixels(data: bytes, band_bits: int | None):
    """-> (w, h, [one bytearray per colour, one byte per pixel, 1 = ink])."""
    s, alpha, w, h, most, chans = _parse(data)
    total = w * h
    if not band_bits or band_bits <= 0:
        band_bits = total
    others = _others(most)
    out = [bytearray() for _ in chans]
    try:
        for b_start in range(0, total, band_bits):
            b_end = min(b_start + band_bits, total)
            for ch, dst in zip(chans, out):
                band = bytearray(b_end - b_start)
                _decode_channel_band(s, alpha, w, most, others, ch, b_start, b_end, band)
                dst += band
    except IndexError:
        raise ValueError("truncated ECO stream") from None
    return w, h, out


def header(data: bytes) -> tuple[int, int, int]:
    """(W, H, N) of an ECO file, after checking its tables and chain codes line up."""
    _, _, w, h, _, chans = _parse(data)
    return w, h, len(chans)


def decode(data: bytes, band_bytes: int = BAND_BYTES) -> bytes:
    """Europa ECO file -> panel plane (0 = ink), decoded band by band as the tag does."""
    _, _, w, h, _, chans = _parse(data)
    if (w, h) != (W, H):
        raise ValueError("not a 152x296 plane")
    if len(chans) != 1:
        raise ValueError("palette size must be 1")
    _, _, (px,) = _decode_pixels(data, band_bytes * 8)
    return _pack_bits(px).translate(_INVERT)


def decode_multicolor(data: bytes, band_rows: int | None = BWRY_BAND_ROWS
                      ) -> tuple[int, int, list[bytes]]:
    """ECO file -> (W, H, masks): one mask per colour in palette order, packed MSB first
    over the raster (1 = ink, ceil(W*H / 8) bytes). Decoded band_rows rows at a time,
    as Ganymede does (None or 0: the whole image as one band)."""
    w, h, px = _decode_pixels(data, band_rows * _parse_w(data) if band_rows else None)
    return w, h, [_pack_bits(p) for p in px]


def _parse_w(data: bytes) -> int:
    s = _bitstring(bytes(data[:16]))
    try:
        alpha = int(s[:2], 2) + 1
        return _varint(s, 2, alpha)[0]
    except (IndexError, ValueError):
        raise ValueError("truncated ECO stream") from None


def decode_indexed(data: bytes, band_rows: int | None = BWRY_BAND_ROWS
                   ) -> tuple[int, int, int, bytes]:
    """ECO file -> (W, H, N, pixels): one byte per pixel, 0 = white, c + 1 = palette
    colour c (a later colour wins where masks overlap)."""
    w, h, px = _decode_pixels(data, band_rows * _parse_w(data) if band_rows else None)
    total = w * h
    acc = 0
    weight = 1
    # pixel = highest colour present: build it from one-hot masks without a Python loop
    if len(px) <= 7:
        for p in px:
            acc |= int.from_bytes(p, "big") * weight
            weight <<= 1
        bits = acc.to_bytes(total, "big")
        table = bytes(b.bit_length() for b in range(256))
        return w, h, len(px), bits.translate(table)
    out = bytearray(total)
    for c, p in enumerate(px):
        i = p.find(1)
        while i != -1:
            out[i] = c + 1
            i = p.find(1, i + 1)
    return w, h, len(px), bytes(out)


def decode_bwry(data: bytes, band_rows: int | None = BWRY_BAND_ROWS) -> bytes:
    """Ganymede ECO file (N <= 3: black, red, yellow) -> the native 2bpp frame
    (96,000 bytes for 480x800), painted black, yellow, red on white as the tag does."""
    w, h, px = _decode_pixels(data, band_rows * _parse_w(data) if band_rows else None)
    if len(px) > 3:
        raise ValueError(f"a BWRY panel has 3 inks, the file has {len(px)}")
    if (w * h) % 4:
        raise ValueError("a 2bpp frame needs W*H to be a multiple of 4")
    # bit p of each pixel's key = colour p has ink; then the tag's paint order decides
    acc = 0
    for c, p in enumerate(px):
        acc |= int.from_bytes(p, "big") << c
    key = acc.to_bytes(w * h, "big") if px else bytes(w * h)
    table = bytearray(256)
    for k in range(256):
        code = BWRY_WHITE
        for c in BWRY_PAINT:
            if c < len(px) and k >> c & 1:
                code = BWRY_CHANNELS[c]
        table[k] = code
    return _pack_2bpp(key.translate(table))
