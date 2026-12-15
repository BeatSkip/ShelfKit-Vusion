#!/usr/bin/env python3
"""png2epd.py - convert a color PNG into C arrays for the imagotag e-paper.

Target: GDEW026Z39 driven as 152 (wide) x 296 (tall), IL0373, two 1-bit planes:
  0x10 plane = black/white  (bit 0 = black ink)
  0x13 plane = red          (bit 0 = red ink)
Row-major, MSB of each byte = leftmost pixel, 1 = white.

The panel is mounted rotated, so landscape images need --rotate 90 (default):
the source image's LEFT edge becomes the top of the displayed frame.

Usage (run it from a target folder so the default --out-dir src lands there):
  python ../ShelfKit-Server/shelfkit/png2epd.py polyform-eink.png [--rotate 90] [--dither]

Output: <out-dir>/epd_image.c and <out-dir>/epd_image.h

Ganymede's 7.4" BWRY panel (800x480, black/white/yellow/red, 2 bits per pixel)
is encoded by to_bwry_planes() / load_bwry_planes() below; the server and
hubhost.py use those, the C-array output here is Europa's.
"""

import argparse
import os
import sys

try:
    from PIL import Image
except ImportError:
    sys.exit("Pillow is required:  pip install pillow")

PALETTE = {"white": (255, 255, 255), "black": (0, 0, 0), "red": (255, 0, 0)}

# Panel geometry - EPD_W x EPD_H in Shelfkit-*/src/epd.h. The GDEW026Z39 is
# driven rotated, so only two footprints are reachable: a 296x152 landscape
# source needs --rotate 90, a 152x296 portrait one needs --rotate 0.
PANEL_W, PANEL_H = 152, 296


def classify(r, g, b):
    """Nearest palette color in RGB space (works for the dithered case too)."""
    d = {k: (r - cr) ** 2 + (g - cg) ** 2 + (b - cb) ** 2
         for k, (cr, cg, cb) in PALETTE.items()}
    return min(d, key=d.get)


def to_planes(img, dither):
    """Return (bw, red) bytearrays, MSB-first rows, 0 = ink."""
    w, h = img.size
    px = img.load()

    if not dither:
        out_bw = bytearray([0xFF]) * (w * h // 8)
        out_red = bytearray([0xFF]) * (w * h // 8)
        for y in range(h):
            for x in range(w):
                r, g, b, a = px[x, y]
                # composite over the white substrate
                if a < 255:
                    r = (r * a + 255 * (255 - a)) // 255
                    g = (g * a + 255 * (255 - a)) // 255
                    b = (b * a + 255 * (255 - a)) // 255
                lum = (3 * r + 6 * g + b) // 10
                if r > 110 and r > g + 40 and r > b + 40:
                    kind = "red"
                elif lum < 110:
                    kind = "black"
                else:
                    kind = "white"
                if kind != "white":
                    idx = (y * w + x) >> 3
                    mask = 0x80 >> (x & 7)
                    if kind == "red":
                        out_red[idx] &= ~mask
                    else:
                        out_bw[idx] &= ~mask
        return out_bw, out_red

    # Floyd-Steinberg error diffusion to the 3-color palette
    rbuf = bytearray(w * h)
    gbuf = bytearray(w * h)
    bbuf = bytearray(w * h)
    out_bw = bytearray([0xFF]) * (w * h // 8)
    out_red = bytearray([0xFF]) * (w * h // 8)
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            if a < 255:
                r = (r * a + 255 * (255 - a)) // 255
                g = (g * a + 255 * (255 - a)) // 255
                b = (b * a + 255 * (255 - a)) // 255
            i = y * w + x
            r, g, b = min(255, max(0, r + rbuf[i])), min(255, max(0, g + gbuf[i])), min(255, max(0, b + bbuf[i]))
            kind = classify(r, g, b)
            pr, pg, pb = PALETTE[kind]
            er, eg, eb = r - pr, g - pg, b - pb
            for dx, dy, wgt in ((1, 0, 7), (-1, 1, 3), (0, 1, 5), (1, 1, 1)):
                nx, ny = x + dx, y + dy
                if 0 <= nx < w and 0 <= ny < h:
                    ni = ny * w + nx
                    rbuf[ni] = min(255, max(0, rbuf[ni] + er * wgt // 16))
                    gbuf[ni] = min(255, max(0, gbuf[ni] + eg * wgt // 16))
                    bbuf[ni] = min(255, max(0, bbuf[ni] + eb * wgt // 16))
            if kind != "white":
                idx = i >> 3
                mask = 0x80 >> (x & 7)
                if kind == "red":
                    out_red[idx] &= ~mask
                else:
                    out_bw[idx] &= ~mask
    return out_bw, out_red


def fit_rotation(path, preferred=90, panel=(PANEL_W, PANEL_H)):
    """Pick a rotation of `path` that fits the panel.

    Returns (angle, source size, size after that angle); angle is None when no
    rotation fits, and then the third value is the source size again.

    Only the footprint depends on the angle - 90 and 270 swap width and height,
    0 and 180 keep it - so this turns "it rotated and says it does not fit" into
    the right angle instead. `preferred` is tried first so a landscape source
    keeps needing the same 90 degrees it always did. `panel` is the footprint to
    reach, Europa's by default; (BWRY_NATIVE_W, BWRY_NATIVE_H) for Ganymede.
    """
    with Image.open(path) as img:
        width, height = img.size
    for angle in (preferred, 0, 90, 180, 270):
        w, h = (height, width) if angle % 180 == 90 else (width, height)
        if (w, h) == tuple(panel):
            return angle, (width, height), (w, h)
    return None, (width, height), (width, height)


def load_planes(path, rotate=90, dither=False):
    """Open a PNG, rotate it for the panel and return (bw, red) planes."""
    img = Image.open(path).convert("RGBA")
    if rotate:
        # PIL rotates counterclockwise; ROTATE_270 = 90 deg clockwise,
        # which puts the source LEFT edge at the top of the result.
        img = img.rotate((360 - rotate) % 360, expand=True)
    if img.size != (PANEL_W, PANEL_H):
        sys.exit(f"{path}: rotated size {img.size[0]}x{img.size[1]} != {PANEL_W}x{PANEL_H} "
                 f"(EPD_W x EPD_H in epd.h); resize the source accordingly")
    return to_planes(img, dither)


# ── Ganymede: Vusion 7.4" BWRY (E2741QS0B3), board 0x13 ──────────────────────
# Upright the panel is 800 wide x 480 tall (landscape, as apps draw it). It scans
# 480 x 800 natively, 2 bits per pixel, MSB = leftmost pixel:
#   00 black, 01 white, 10 yellow, 11 red   (EPD_COL_* in ganymede/include/epd_bwry.h)
# An upright frame is turned 90 degrees clockwise into the native scan - the same
# convention as Europa's --rotate 90: the upright LEFT edge becomes native row 0.
#
# The 96,000-byte frame does not fit SM_OP_IMG_CHUNK's 16-bit offset, so it travels
# as two plain 48,000-byte halves: plane 0 (SM_PLANE_BW) = native rows 0..399,
# plane 1 (SM_PLANE_RED) = native rows 400..799. No ECO compression.
BWRY_W, BWRY_H = 800, 480                           # upright (preset) size
BWRY_NATIVE_W, BWRY_NATIVE_H = 480, 800             # the panel's scan
BWRY_ROW_BYTES = BWRY_NATIVE_W // 4                 # 120
BWRY_FRAME_BYTES = BWRY_ROW_BYTES * BWRY_NATIVE_H   # 96,000
BWRY_PLANE_BYTES = BWRY_FRAME_BYTES // 2            # 48,000
BWRY_SPLIT_ROW = BWRY_NATIVE_H // 2                 # 400
BWRY_BLACK, BWRY_WHITE, BWRY_YELLOW, BWRY_RED = 0, 1, 2, 3
# index = the 2-bit code
BWRY_COLORS = ((0, 0, 0), (255, 255, 255), (255, 255, 0), (255, 0, 0))
BWRY_PALETTE = {"black": BWRY_COLORS[0], "white": BWRY_COLORS[1],
                "yellow": BWRY_COLORS[2], "red": BWRY_COLORS[3]}
_BAYER4 = ((0, 8, 2, 10), (12, 4, 14, 6), (3, 11, 1, 9), (15, 7, 13, 5))
# quantize() leaves indices 4..255 for the padding entries (copies of black): fold them back
_FOLD = bytes(i if i < 4 else BWRY_BLACK for i in range(256))
_UNPACK = tuple(bytes((i >> s) & 3 for i in range(256)) for s in (6, 4, 2, 0))


def _dither_mode(dither):
    """False/None/"threshold" -> None, True/"floyd-steinberg" -> "fs", "bayer4" -> "bayer4"."""
    if dither in (True, "floyd-steinberg", "fs"):
        return "fs"
    if dither == "bayer4":
        return "bayer4"
    return None


def _flatten_rgb(img):
    """RGB, with any transparency composited over the white substrate."""
    if img.mode in ("RGBA", "LA", "P", "PA"):
        rgba = img.convert("RGBA")
        canvas = Image.new("RGBA", rgba.size, (255, 255, 255, 255))
        canvas.alpha_composite(rgba)
        return canvas.convert("RGB")
    return img.convert("RGB")


def _bwry_palette_image():
    pal = Image.new("P", (1, 1))
    flat = [c for rgb in BWRY_COLORS for c in rgb]
    pal.putpalette(flat + list(BWRY_COLORS[BWRY_BLACK]) * (256 - len(BWRY_COLORS)))
    return pal


def _bayer_nudged(rgb):
    """The image with the 4x4 ordered-dither offsets (-30 .. +30) added to every channel."""
    from PIL import ImageChops
    w, h = rgb.size
    rows = [bytes(int((_BAYER4[y][x & 3] + 0.5) * 4) for x in range(w)) for y in range(4)]
    tile = Image.frombytes("L", (w, h), b"".join(rows[y & 3] for y in range(h)))
    return ImageChops.add(rgb, Image.merge("RGB", (tile, tile, tile)), 1.0, -32)


def bwry_codes(img, dither=False):
    """One 2-bit colour code (0..3) per pixel, row-major, as bytes.

    Nearest colour in RGB; dither = True / "floyd-steinberg" diffuses the error
    (Floyd-Steinberg, Pillow's C implementation - 384,000 pixels in Python would take
    seconds), "bayer4" is the 4x4 ordered dither."""
    rgb = _flatten_rgb(img)
    mode = _dither_mode(dither)
    if mode == "bayer4":
        rgb = _bayer_nudged(rgb)
    dith = getattr(Image, "Dither", Image)
    q = rgb.quantize(palette=_bwry_palette_image(),
                     dither=dith.FLOYDSTEINBERG if mode == "fs" else dith.NONE)
    return q.tobytes().translate(_FOLD)


def pack_2bpp(codes):
    """Codes (0..3, one per pixel) -> bytes, 4 pixels each, MSB = first pixel."""
    codes = bytes(codes)
    if len(codes) % 4:
        raise ValueError("2bpp packing needs a multiple of 4 pixels")
    return bytes((a << 6) | (b << 4) | (c << 2) | d
                 for a, b, c, d in zip(codes[0::4], codes[1::4], codes[2::4], codes[3::4]))


def unpack_2bpp(data):
    """Inverse of pack_2bpp()."""
    data = bytes(data)
    out = bytearray(len(data) * 4)
    for k, table in enumerate(_UNPACK):
        out[k::4] = data.translate(table)
    return bytes(out)


def bwry_native(img):
    """An upright 800x480 frame turned into the native 480x800 scan (a native-sized
    image is returned as it is)."""
    if img.size == (BWRY_NATIVE_W, BWRY_NATIVE_H):
        return img
    if img.size != (BWRY_W, BWRY_H):
        raise ValueError(f"BWRY frame must be {BWRY_W}x{BWRY_H} (upright) or "
                         f"{BWRY_NATIVE_W}x{BWRY_NATIVE_H} (native), not {img.size[0]}x{img.size[1]}")
    return img.rotate(-90, expand=True)         # clockwise: upright left edge on top


def to_bwry_frame(img, dither=False):
    """The whole 96,000-byte native 2bpp frame of an upright 800x480 (or native 480x800) image."""
    frame = pack_2bpp(bwry_codes(bwry_native(img), dither))
    assert len(frame) == BWRY_FRAME_BYTES
    return frame


def split_bwry(frame):
    """A 96,000-byte frame -> (plane 0, plane 1): native rows 0..399 and 400..799."""
    frame = bytes(frame)
    if len(frame) != BWRY_FRAME_BYTES:
        raise ValueError(f"a BWRY frame is {BWRY_FRAME_BYTES} bytes, not {len(frame)}")
    return frame[:BWRY_PLANE_BYTES], frame[BWRY_PLANE_BYTES:]


def to_bwry_planes(img, dither=False):
    """(plane 0, plane 1), 48,000 bytes each, for SM_OP_IMG_CHUNK on SM_PLANE_BW / _RED."""
    return split_bwry(to_bwry_frame(img, dither))


def bwry_planes_to_image(plane0, plane1, upright=True):
    """The two transport halves back as black/white/yellow/red pixels - the on-glass
    frame, upright 800x480 by default, else in the native 480x800 scan."""
    frame = bytes(plane0) + bytes(plane1)
    if len(frame) != BWRY_FRAME_BYTES:
        raise ValueError(f"BWRY planes must add up to {BWRY_FRAME_BYTES} bytes, not {len(frame)}")
    img = Image.frombytes("P", (BWRY_NATIVE_W, BWRY_NATIVE_H), unpack_2bpp(frame))
    img.putpalette([c for rgb in BWRY_COLORS for c in rgb])
    img = img.convert("RGB")
    return img.rotate(90, expand=True) if upright else img


def load_bwry_planes(path, rotate=0, dither=False):
    """Open a PNG, rotate it (clockwise, like load_planes) and return the BWRY halves.
    After rotation it must be 800x480 (upright) or 480x800 (native scan)."""
    img = Image.open(path).convert("RGBA")
    if rotate:
        img = img.rotate((360 - rotate) % 360, expand=True)
    if img.size not in ((BWRY_W, BWRY_H), (BWRY_NATIVE_W, BWRY_NATIVE_H)):
        sys.exit(f"{path}: rotated size {img.size[0]}x{img.size[1]} is neither "
                 f"{BWRY_W}x{BWRY_H} nor {BWRY_NATIVE_W}x{BWRY_NATIVE_H}; resize the source")
    return to_bwry_planes(img, dither)


def c_array(name, data):
    lines = [f"const unsigned char {name}[EPD_PLANE_BYTES] = {{"]
    for i in range(0, len(data), 16):
        chunk = ", ".join(f"0x{b:02X}" for b in data[i:i + 16])
        lines.append(f"    {chunk},")
    lines.append("};")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("png")
    ap.add_argument("--rotate", type=int, default=90, choices=[0, 90, 180, 270],
                    help="rotation applied BEFORE conversion (90 = source left edge on top)")
    ap.add_argument("--dither", action="store_true",
                    help="Floyd-Steinberg dithering to white/black/red (nicer gradients)")
    ap.add_argument("--out-dir", default="src")
    args = ap.parse_args()

    img = Image.open(args.png).convert("RGBA")
    print(f"source: {args.png} {img.size[0]}x{img.size[1]}")
    if args.rotate:
        # PIL rotates counterclockwise; ROTATE_270 = 90 deg clockwise,
        # which puts the source LEFT edge at the top of the result.
        ccw = (360 - args.rotate) % 360
        img = img.rotate(ccw, expand=True)
        print(f"rotated {args.rotate} deg -> {img.size[0]}x{img.size[1]}")
    if img.size != (PANEL_W, PANEL_H):
        print(f"warning: rotated size {img.size[0]}x{img.size[1]} != {PANEL_W}x{PANEL_H} "
              f"(EPD_W x EPD_H in src/epd.h); resize the source accordingly")

    bw, red = to_planes(img, args.dither)

    def count_ink(data):
        n = 0
        for b in data:
            for bit in range(8):
                if not ((b >> (7 - bit)) & 1):
                    n += 1
        return n

    ink_bw = count_ink(bw)
    ink_red = count_ink(red)
    print(f"black ink pixels: {ink_bw} ({100*ink_bw//(PANEL_W*PANEL_H)}%), red ink pixels: {ink_red} ({100*ink_red//(PANEL_W*PANEL_H)}%)")

    c_path = os.path.join(args.out_dir, "epd_image.c")
    h_path = os.path.join(args.out_dir, "epd_image.h")
    with open(c_path, "w") as f:
        f.write("/* Generated by png2epd.py from %s (rotate=%d, dither=%s) - do not edit */\n"
                % (os.path.basename(args.png), args.rotate, "on" if args.dither else "off"))
        f.write('#include "epd_image.h"\n\n')
        f.write(c_array("epd_image_bw", bw) + "\n\n")
        f.write(c_array("epd_image_red", red) + "\n")
    with open(h_path, "w") as f:
        f.write("/* Generated by png2epd.py - do not edit */\n")
        f.write("#ifndef EPD_IMAGE_H\n#define EPD_IMAGE_H\n\n")
        f.write('#include "epd.h"\n\n')
        f.write("/* Black/white plane and red plane, EPD_PLANE_BYTES each.\n")
        f.write("   0 = ink, 1 = white; pass to epd_upload(0x10/0x13, ...). */\n")
        f.write("extern const unsigned char epd_image_bw[EPD_PLANE_BYTES];\n")
        f.write("extern const unsigned char epd_image_red[EPD_PLANE_BYTES];\n\n")
        f.write("#endif /* EPD_IMAGE_H */\n")
    print(f"wrote {c_path} and {h_path}")


if __name__ == "__main__":
    main()
