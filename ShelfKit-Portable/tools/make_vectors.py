#!/usr/bin/env python3
"""Writes the test vectors for the app's encoder from the server's own Python encoder.

    python ShelfKit-Portable/tools/make_vectors.py

For every case: <name>.codes.gz (800x480 upright, one panel code per byte), <name>.frame.gz
(the native 2bpp frame) and <name>.eco.gz (the compressed file the tag decodes). Needs Pillow.
"""
import gzip
import random
import sys
from pathlib import Path

from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent.parent / "ShelfKit-Server"))
from shelfkit import eco, png2epd  # noqa: E402

OUT = HERE.parent / "android/app/src/test/resources"
BLACK, WHITE, YELLOW, RED = (0, 0, 0), (255, 255, 255), (255, 255, 0), (255, 0, 0)


def blank():
    return Image.new("RGB", (800, 480), WHITE)


def shapes():
    im = blank()
    d = ImageDraw.Draw(im)
    d.rectangle((0, 0, 799, 90), fill=RED)
    d.ellipse((60, 130, 360, 430), fill=YELLOW, outline=BLACK, width=9)
    d.line((400, 460, 790, 110), fill=BLACK, width=7)
    for i in range(12):
        d.rectangle((430 + i * 28, 300 + i * 6, 445 + i * 28, 440), fill=(BLACK, RED, YELLOW)[i % 3])
    d.rectangle((0, 0, 799, 479), outline=BLACK)
    return im


def noise():
    rnd = random.Random(7)
    im = shapes()
    px = im.load()
    for _ in range(6000):
        px[rnd.randrange(800), rnd.randrange(480)] = rnd.choice((BLACK, WHITE, YELLOW, RED))
    return im


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    for case in (blank, shapes, noise):
        im = case()
        codes = png2epd.bwry_codes(im)
        frame = png2epd.to_bwry_frame(im)
        packed = eco.compress_bwry(frame)
        assert eco.decode_bwry(packed) == frame
        for kind, data in (("codes", codes), ("frame", frame), ("eco", packed)):
            (OUT / f"{case.__name__}.{kind}.gz").write_bytes(gzip.compress(data, 9, mtime=0))
        print(f"{case.__name__}: {len(packed)} bytes compressed")


if __name__ == "__main__":
    main()
