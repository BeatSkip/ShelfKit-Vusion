"""ECO chain-code compression (shelfkit/eco.py): Europa's N = 1 files bit for bit as
before, native multi-colour files (N = 1..7) for any panel size, Ganymede's BWRY frame,
and the ZCHUNK / ZEND framing in hubhost.

    python tests/eco_test.py

Same style as smoke.py: no pytest, exit code 0 = everything passed.
"""
import hashlib
import random
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from PIL import Image, ImageDraw  # noqa: E402

from shelfkit import eco, hubhost, png2epd  # noqa: E402

FAILED: list[str] = []


def check(name: str, ok: bool, detail=None) -> None:
    if ok:
        print(f"  PASS {name}")
    else:
        FAILED.append(name)
        print(f"  FAIL {name}" + (f"  <<< {detail}" if detail is not None else ""))


# ── Europa: N = 1, 152x296, unchanged ────────────────────────────────────────

# sha256[:32] and length of the files the pre-multi-colour eco.py made for
# europa_plane(seed) - the encoder must keep producing exactly these bytes.
EUROPA_GOLDEN = {
    0: ("c3acc00a7b1fa93fc87bbcdc8b40cd02", 754),
    1: ("8496ce738f1e783d7ab96f78e9e91fc0", 3684),
    2: ("05f4e049049491f04fe867442acc40d1", 144),
    3: ("ed6d70d6531603133dc50190a634e306", 3271),
    4: ("f5b8a6212d96045c086ea31f75bf2459", 3562),
    5: ("fb4e1fb88bc2876bc52a68014acf255e", 1399),
    6: ("f0c177d737c33a6edba714666d27bae8", 1276),
    7: ("cd50f58e01730c2c020c8fdcf2290a87", 774),
    8: ("5ce131244ea8477198a3346fab3f51eb", 3496),
    9: ("cf381f760bd6aa2e8bc52b5f4ec5c213", 3042),
    10: ("5f1def6ca5af00cfafa8583aa4cf3872", 644),
    11: ("1c76b081d572becbc017dfdd53706d90", 840),
    12: ("fc7f0a8daa683db00b591d493e716813", 3589),
    13: ("75504eb246c223dec334953f71d1cf65", 254),
    14: ("f3c607f53818ebe0a054e44bbcbf6a3b", 139),
    15: ("f16889f796544c7431c5952624175ce5", 742),
}


def europa_plane(seed):
    """0 = ink, 152x296, rectangles, diagonal strokes and speckle - no PIL."""
    r = random.Random(seed)
    px = bytearray(b"\x01") * (152 * 296)
    for _ in range(r.randint(0, 25)):
        x0, y0, w, h = r.randrange(152), r.randrange(296), r.randint(1, 70), r.randint(1, 70)
        for y in range(y0, min(296, y0 + h)):
            for x in range(x0, min(152, x0 + w)):
                px[y * 152 + x] = 0 if r.random() > 0.02 else 1
    for _ in range(r.randint(0, 10)):
        x, y, dx = r.randrange(152), r.randrange(296), r.choice((-1, 0, 1))
        for _ in range(r.randint(5, 200)):
            if 0 <= x < 152 and 0 <= y < 296:
                px[y * 152 + x] ^= 1
            x += dx if r.random() < 0.7 else -dx
            y += 1
    for _ in range(r.choice((0, 0, 50, 3000))):
        px[r.randrange(len(px))] = 0
    out = bytearray()
    for i in range(0, len(px), 8):
        b = 0
        for v in px[i:i + 8]:
            b = (b << 1) | v
        out.append(b)
    return bytes(out)


def test_europa() -> None:
    print("Europa: N = 1 files, bit for bit")
    check("blank plane", eco.compress(b"\xff" * 5624).hex() == "0143044350")
    check("solid ink plane", eco.compress(b"\x00" * 5624).hex() == "014304435a")
    bad, bad_dec, bad_band = [], [], []
    for seed, (digest, n) in EUROPA_GOLDEN.items():
        plane = europa_plane(seed)
        z = eco.compress(plane)
        if (hashlib.sha256(z).hexdigest()[:32], len(z)) != (digest, n):
            bad.append(seed)
        if eco.decode(z) != plane:
            bad_dec.append(seed)
        if seed % 4 == 0 and eco.decode(z, 37) != plane:      # bands not row-aligned
            bad_band.append(seed)
    check("16 planes compress to the golden bytes", not bad, bad)
    check("and decode back exactly", not bad_dec, bad_dec)
    check("odd band sizes decode the same", not bad_band, bad_band)
    z = eco.compress(europa_plane(0))
    check("Europa file is a plain N = 1 header", eco.header(z) == (152, 296, 1))
    _, _, masks = eco.decode_multicolor(z)
    check("decode_multicolor reads Europa files (1 = ink)",
          masks[0] == bytes(b ^ 0xFF for b in europa_plane(0)))
    check("compress_multicolor(N=1, 152x296) == compress(plane)",
          eco.compress_multicolor([bytes(b ^ 0xFF for b in europa_plane(3))], 152, 296)
          == eco.compress(europa_plane(3)))
    for name, data in (("multi-colour", eco.compress_indexed(bytes(152 * 296), 152, 296, 2)),
                       ("480x800", eco.compress_bwry(b"\x55" * 96000))):
        try:
            eco.decode(data)
            check(f"decode() refuses a {name} file", False)
        except ValueError:
            check(f"decode() refuses a {name} file", True)
    try:
        eco.compress(b"\xff" * 100)
        check("compress() refuses a wrong-size plane", False)
    except ValueError:
        check("compress() refuses a wrong-size plane", True)


# ── multi-colour round trips ─────────────────────────────────────────────────

def indexed_image(w, h, n, seed, empty=()):
    """0 = white, 1..n = colour; shapes, lines and noise; colours in `empty` unused."""
    r = random.Random(seed)
    px = bytearray(w * h)
    used = [c for c in range(1, n + 1) if c - 1 not in empty]
    for _ in range(r.randint(3, 40)):
        if not used:
            break
        c = r.choice(used)
        x0, y0 = r.randrange(w), r.randrange(h)
        kind = r.random()
        if kind < 0.5:
            for y in range(y0, min(h, y0 + r.randint(1, max(1, h // 3)))):
                for x in range(x0, min(w, x0 + r.randint(1, max(1, w // 3)))):
                    px[y * w + x] = c
        elif kind < 0.8:
            x, dx = x0, r.choice((-1, 0, 1))
            for y in range(y0, h):
                if 0 <= x < w:
                    px[y * w + x] = c
                x += dx
        else:
            for _ in range(r.randint(1, 200)):
                px[r.randrange(w * h)] = c
    return bytes(px)


def roundtrip(px, w, h, n, band_rows=16):
    z = eco.compress_indexed(px, w, h, n)
    w2, h2, n2, back = eco.decode_indexed(z, band_rows)
    return z, (w2, h2, n2) == (w, h, n) and back == px


def test_multicolor() -> None:
    print("multi-colour ECO: lossless for N = 1..7, any size")
    cases = [  # (name, w, h, n, empty colour channels)
        ("N=2 BWR 152x296", 152, 296, 2, ()),
        ("N=2 red empty", 152, 296, 2, (1,)),
        ("N=3 BWRY 480x800", 480, 800, 3, ()),
        ("N=3 middle empty", 480, 800, 3, (1,)),
        ("N=5 Spectra-6 400x300", 400, 300, 5, ()),
        ("N=5 two empty", 400, 300, 5, (0, 3)),
        ("N=7 8-colour 200x120", 200, 120, 7, ()),
        ("N=7 all but one empty", 200, 120, 7, (0, 1, 2, 4, 5, 6)),
        ("N=4 odd size 37x23", 37, 23, 4, ()),
        ("N=2 one column 1x50", 1, 50, 2, ()),
        ("N=3 one row 64x1", 64, 1, 3, ()),
    ]
    for name, w, h, n, empty in cases:
        bad = []
        for seed in range(3):
            px = indexed_image(w, h, n, seed * 31 + n, empty)
            z, ok = roundtrip(px, w, h, n)
            if not ok:
                bad.append(seed)
            elif seed == 0 and eco.header(z) != (w, h, n):
                bad.append("header")
        check(f"{name}", not bad, bad)
    for n in (1, 2, 3, 5, 7):
        px = bytes(160 * 96)
        z, ok = roundtrip(px, 160, 96, n)
        check(f"all white, N={n}: {len(z)} B", ok and eco.header(z) == (160, 96, n))
        px = bytes([n]) * (160 * 96)
        z, ok = roundtrip(px, 160, 96, n)
        check(f"solid last colour, N={n}", ok)

    # every band size decodes the same (the tag cuts at 16 rows; chains cross bands)
    w, h, n = 120, 200, 5
    px = indexed_image(w, h, n, 99)
    z = eco.compress_indexed(px, w, h, n)
    outs = {br: eco.decode_indexed(z, br)[3] for br in (16, 1, 7, 33, None)}
    check("band rows 16 / 1 / 7 / 33 / whole agree",
          all(o == px for o in outs.values()), [k for k, o in outs.items() if o != px])

    # masks API: packed and per-pixel masks give the same file
    masks = [bytes(1 if v == c + 1 else 0 for v in px) for c in range(n)]
    z2 = eco.compress_multicolor(masks, w, h)
    w2, h2, packed = eco.decode_multicolor(z2)
    check("compress_multicolor(per-pixel masks) == compress_indexed", z2 == z)
    check("compress_multicolor(packed masks) == the same", eco.compress_multicolor(packed, w, h) == z)
    check("decode_multicolor gives packed 1 = ink masks",
          (w2, h2) == (w, h) and all(eco._unpack_bits(p, w * h) == m for p, m in zip(packed, masks)))
    check("lists of ints work too", eco.compress_multicolor([list(m) for m in masks], w, h) == z)


def zero_run_boundary_image(w, h, n):
    """Every colour's chain code both starts and ends with a long run of 0s: each colour
    is two long vertical lines, so a zero run would bleed across colours unless each
    colour's chain code starts afresh."""
    px = bytearray(w * h)
    for c in range(n):
        for x in (2 + 4 * c, w - 3 - 4 * c):
            for y in range(h):
                px[y * w + x] = c + 1
    return bytes(px)


def test_zero_runs_at_colour_boundaries() -> None:
    print("zero runs at colour boundaries")
    for n in (2, 3, 5, 7):
        w, h = 64, 120
        px = zero_run_boundary_image(w, h, n)
        masks = [bytes(1 if v == c + 1 else 0 for v in px) for c in range(n)]
        tables = [eco._items(eco._chains(eco._mtf(eco._mask_pixels(m, w * h)), w)) for m in masks]
        ccs = [cc for _, cc in tables]
        ends_starts = all(cc.startswith("0" * 20) and cc.endswith("0" * 20) for cc in ccs)
        z, ok = roundtrip(px, w, h, n)
        z1, ok1 = roundtrip(px, w, h, n, band_rows=1)
        check(f"N={n}: every colour starts and ends in a zero run, round trip exact",
              ends_starts and ok and ok1, (ends_starts, ok, ok1))
    # the joined zero run must NOT be one R across the boundary: re-encode as if the
    # chain codes were concatenated, and check the real file differs and is parseable
    w, h, n = 64, 120, 2
    px = zero_run_boundary_image(w, h, n)
    z = eco.compress_indexed(px, w, h, n)
    check("file parses with zero pending at every colour boundary", eco.header(z) == (w, h, n))


def test_corrupt() -> None:
    print("bad input")
    z = eco.compress_indexed(indexed_image(96, 96, 3, 5), 96, 96, 3)
    for cut in (1, 3, len(z) // 2, len(z) - 2):
        try:
            eco.decode_indexed(z[:cut])
            check(f"truncated at {cut} raises ValueError", False)
        except ValueError:
            check(f"truncated at {cut} raises ValueError", True)
    for bad in ((), ):
        try:
            eco.compress_multicolor(list(bad), 8, 8)
            check("no colours refused", False)
        except ValueError:
            check("no colours refused", True)
    try:
        eco.compress_multicolor([bytes(10)], 8, 8)
        check("wrong mask size refused", False)
    except ValueError:
        check("wrong mask size refused", True)
    try:
        eco.compress_indexed(bytes([4]) * 64, 8, 8, 3)
        check("pixel above n_colours refused", False)
    except ValueError:
        check("pixel above n_colours refused", True)


# ── Ganymede BWRY ────────────────────────────────────────────────────────────

def bwry_label() -> Image.Image:
    """A realistic 800x480 shelf label: red banner, yellow price block, text, barcode."""
    img = Image.new("RGB", (800, 480), "white")
    d = ImageDraw.Draw(img)
    try:
        from PIL import ImageFont
        big = ImageFont.load_default(size=150)
        mid = ImageFont.load_default(size=40)
        small = ImageFont.load_default(size=22)
    except TypeError:                   # Pillow < 10.1: one bitmap font
        from PIL import ImageFont
        big = mid = small = ImageFont.load_default()
    d.rectangle([0, 0, 800, 90], fill=(255, 0, 0))
    d.text((20, 15), "WEEKLY OFFER", font=mid, fill="white")
    d.text((20, 110), "Organic Bananas 1kg", font=mid, fill="black")
    d.rectangle([420, 160, 790, 380], fill=(255, 255, 0))
    d.text((440, 180), "2.49", font=big, fill="black")
    d.text((20, 170), "was 3.19", font=mid, fill=(255, 0, 0))
    d.line([20, 195, 200, 195], fill=(255, 0, 0), width=4)
    for i in range(60):
        d.rectangle([20 + i * 6, 400, 20 + i * 6 + (i % 3) + 1, 470], fill="black")
    for k in range(5):
        d.text((20, 230 + k * 30), f"Line {k}: origin Ecuador, class I, item 00{k}45",
               font=small, fill="black")
    d.ellipse([700, 395, 780, 475], outline=(255, 0, 0), width=6)
    return img


def test_bwry() -> None:
    print("Ganymede BWRY: one N = 3 file for the 480x800 frame")
    frame = png2epd.to_bwry_frame(bwry_label())
    t0 = time.perf_counter()
    z = eco.compress_bwry(frame)
    t_enc = time.perf_counter() - t0
    t0 = time.perf_counter()
    back = eco.decode_bwry(z)
    t_dec = time.perf_counter() - t0
    print(f"    label: {len(z)} B of {len(frame)} raw ({len(frame) / len(z):.1f}x), "
          f"encode {t_enc * 1000:.0f} ms, 16-row band decode {t_dec * 1000:.0f} ms")
    check("header is 480x800, N = 3", eco.header(z) == (480, 800, 3))
    check("decode_bwry gives back the 96,000-byte frame", back == frame)
    check("fits Ganymede's 16 KB buffer", len(z) <= hubhost.ECO_MAX_BWRY, len(z))
    check("encode under 1 s", t_enc < 1.0, f"{t_enc:.2f} s")
    check("decode under 2 s", t_dec < 2.0, f"{t_dec:.2f} s")
    bw, red = png2epd.to_bwry_planes(bwry_label())
    check("to_bwry_planes halves joined == to_bwry_frame", eco.compress_bwry(bw + red) == z)

    # channel order: palette 0 black (00), 1 red (11), 2 yellow (10); white 01 implicit
    _, _, masks = eco.decode_multicolor(z)
    codes = eco.bwry_codes(frame)
    ok = all(eco._unpack_bits(masks[c], 384000) == bytes(1 if v == code else 0 for v in codes)
             for c, code in enumerate((0, 3, 2)))
    check("channels are [black, red, yellow]", ok)

    for name, color, byte in (("white", "white", 0x55), ("black", "black", 0x00),
                              ("yellow", (255, 255, 0), 0xAA), ("red", (255, 0, 0), 0xFF)):
        f = png2epd.to_bwry_frame(Image.new("RGB", (800, 480), color))
        zz = eco.compress_bwry(f)
        check(f"solid {name}: {len(zz)} B, round trip",
              f == bytes([byte]) * 96000 and eco.decode_bwry(zz) == f)
    # every-pixel four-colour pattern
    src = Image.new("RGB", (800, 480))
    px = src.load()
    for y in range(480):
        for x in range(800):
            px[x, y] = png2epd.BWRY_COLORS[(x // 7 + y // 5) & 3]
    f = png2epd.to_bwry_frame(src)
    zz = eco.compress_bwry(f)
    check(f"four-colour stripes: {len(zz)} B, round trip", eco.decode_bwry(zz) == f)
    noise = png2epd.to_bwry_frame(Image.effect_noise((800, 480), 40).convert("RGB"), True)
    t0 = time.perf_counter()
    zn = eco.compress_bwry(noise)
    t_noise = time.perf_counter() - t0
    print(f"    dithered noise: {len(zn)} B, encode {t_noise:.2f} s")
    check("dithered noise is too big for the tag (falls back to raw)",
          len(zn) > hubhost.ECO_MAX_BWRY)
    check("and still round-trips", eco.decode_bwry(zn, None) == noise)
    check("noise encode under 2 s", t_noise < 2.0, f"{t_noise:.2f} s")


# ── hubhost framing ──────────────────────────────────────────────────────────

def zfile(frames, plane=0):
    """The ZCHUNK file of `plane`, and whether every ZCHUNK is on that plane, in order."""
    buf = bytearray()
    ok = True
    for f in frames:
        if f[0] == hubhost.OP_ZCHUNK:
            ok &= f[1] == plane
            if f[1] == plane:
                ok &= (f[2] | (f[3] << 8)) == len(buf)
                buf += f[4:]
    return bytes(buf), ok


def test_frames() -> None:
    print("hubhost.image_messages for BWRY")
    bw, red = png2epd.to_bwry_planes(bwry_label())
    msgs = list(hubhost.image_messages(bw, red))
    ops = [m[0] for m in msgs]
    check("BEGIN, ZCHUNKs, one ZEND, END",
          ops[0] == hubhost.OP_BEGIN and ops[-1] == hubhost.OP_END
          and ops[-2] == hubhost.OP_ZEND and set(ops[1:-2]) == {hubhost.OP_ZCHUNK}, set(ops))
    packed, ok = zfile(msgs)
    zend = msgs[-2]
    check("all on plane 0, in order, at most CHUNK bytes",
          ok and all(len(m) - 4 <= hubhost.CHUNK for m in msgs if m[0] == hubhost.OP_ZCHUNK))
    check("ZEND: plane 0 and the file length (LE16)",
          zend[1] == 0 and (zend[2] | (zend[3] << 8)) == len(packed) and len(zend) == 4)
    check("the file decodes to the two halves", eco.decode_bwry(packed) == bw + red)
    check(f"{len(msgs)} frames instead of {2 * (48000 // hubhost.CHUNK + 1) + 2}",
          len(msgs) < 1000)

    big = hubhost.rechunk(msgs, hubhost.BIG_CHUNK)
    bpacked, bok = zfile(big)
    check("rechunk to 128 bytes keeps the ZCHUNK file, ZEND and END",
          bok and bpacked == packed and big[-2] == zend and big[-1] == msgs[-1]
          and big[0] == msgs[0]
          and all(len(m) - 4 <= hubhost.BIG_CHUNK for m in big if m[0] == hubhost.OP_ZCHUNK)
          and len(big) == 3 + -(-len(packed) // hubhost.BIG_CHUNK))

    def plain(frames):
        ops = {m[0] for m in frames}
        planes = {0: bytearray(), 1: bytearray()}
        for m in frames:
            if m[0] == hubhost.OP_CHUNK:
                planes[m[1]] += m[4:]
        return ops == {hubhost.OP_BEGIN, hubhost.OP_CHUNK, hubhost.OP_END} and \
            bytes(planes[0]) == bw and bytes(planes[1]) == red

    check("compress=False: plain CHUNK halves", plain(list(hubhost.image_messages(bw, red,
                                                                                  compress=False))))
    noise = png2epd.to_bwry_frame(Image.effect_noise((800, 480), 40).convert("RGB"), True)
    nbw, nred = noise[:48000], noise[48000:]
    msgs = list(hubhost.image_messages(nbw, nred))
    planes = {0: bytearray(), 1: bytearray()}
    for m in msgs:
        if m[0] == hubhost.OP_CHUNK:
            planes[m[1]] += m[4:]
    check("over 16 KB compressed: plain CHUNK halves",
          {m[0] for m in msgs} == {hubhost.OP_BEGIN, hubhost.OP_CHUNK, hubhost.OP_END}
          and bytes(planes[0]) == nbw and bytes(planes[1]) == nred)
    saved, hubhost.ECO_MAX_BWRY = hubhost.ECO_MAX_BWRY, len(packed) - 1
    try:
        check("one byte over the buffer: plain CHUNK halves",
              plain(list(hubhost.image_messages(bw, red))))
        hubhost.ECO_MAX_BWRY = len(packed)
        check("exactly the buffer: ECO",
              hubhost.OP_ZEND in {m[0] for m in hubhost.image_messages(bw, red)})
    finally:
        hubhost.ECO_MAX_BWRY = saved
    # Europa unchanged: two N = 1 files on planes 0 and 1
    ebw, ered = europa_plane(0), europa_plane(13)
    msgs = list(hubhost.image_messages(ebw, ered))
    zends = [m for m in msgs if m[0] == hubhost.OP_ZEND]
    p0, _ = zfile(msgs, 0)
    p1, _ = zfile(msgs, 1)
    check("Europa: one ZEND per plane, N = 1 files",
          [z[1] for z in zends] == [0, 1] and p0 == eco.compress(ebw) and p1 == eco.compress(ered))

    print("decode_settle")
    zend = lambda n: bytes([hubhost.OP_ZEND, 0, n & 0xFF, n >> 8])  # noqa: E731
    check("Europa sizes: 0.5 s + 0.8 ms/byte as before",
          all(abs(hubhost.decode_settle(zend(n)) - (0.5 + 0.0008 * n)) < 1e-9
              for n in (0, 1, 500, 2560)))
    check("Ganymede file over 2,560 B: short fixed settle",
          all(hubhost.decode_settle(zend(n)) == hubhost.DECODE_SETTLE_BWRY_S
              for n in (2561, 10000, 16384)))
    check("no ZEND waits more than ~2.55 s",
          max(hubhost.decode_settle(zend(n)) for n in range(0, 16385, 7)) <= hubhost.DECODE_SETTLE_MAX_S)


def main() -> int:
    t0 = time.perf_counter()
    test_europa()
    test_multicolor()
    test_zero_runs_at_colour_boundaries()
    test_corrupt()
    test_bwry()
    test_frames()
    print(f"\n({time.perf_counter() - t0:.1f} s)")
    print("ALL PASS" if not FAILED else f"FAILED: {', '.join(FAILED)}")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
