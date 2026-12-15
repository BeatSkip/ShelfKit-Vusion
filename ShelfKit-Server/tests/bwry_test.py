"""Ganymede's 7.4" BWRY panel: preset, 2bpp packing, the 48,000 + 48,000 split,
dithering, preview rendering and the transfer frames - and that Europa's 2.6" BWR
pipeline is unchanged.

    python tests/bwry_test.py

Same style as smoke.py: no pytest, exit code 0 = everything passed.
"""
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from PIL import Image  # noqa: E402

from shelfkit import displays, hubhost, png2epd, preview  # noqa: E402

FAILED: list[str] = []
BLACK, WHITE, YELLOW, RED = (0, 0, 0), (255, 255, 255), (255, 255, 0), (255, 0, 0)


def check(name: str, ok: bool, detail=None) -> None:
    if ok:
        print(f"  PASS {name}")
    else:
        FAILED.append(name)
        print(f"  FAIL {name}" + (f"  <<< {detail}" if detail is not None else ""))


def test_presets() -> None:
    print("display presets")
    p = displays.preset("vusion-7.4-bwry")
    check("BWRY preset registered", p is displays.VUSION_74_BWRY and p.id == "vusion-7.4-bwry")
    check("its name", p.name == 'SES-imagotag Vusion 7.4" BWRY (E2741QS0B3)', p.name)
    check("upright 800x480", (p.width, p.height) == (800, 480))
    check("four colours", p.colors == {"black": BLACK, "white": WHITE, "yellow": YELLOW,
                                       "red": RED}, p.colors)
    check("encoding bwry", p.encoding == "bwry" and p.as_dict()["encoding"] == "bwry")
    e = displays.preset(None)
    check("default is still the 2.6 BWR", e.id == "vusion-2.6-bwr" and e.encoding == "bwr"
          and (e.width, e.height) == (152, 296))
    check("board 0x13 -> 7.4 BWRY", displays.preset_for_board(0x13).id == "vusion-7.4-bwry")
    check("board 0x11 -> 2.6 BWR", displays.preset_for_board(0x11).id == "vusion-2.6-bwr")
    check("no board (old firmware) -> default",
          displays.preset_for_board(None).id == displays.DEFAULT_PRESET)
    check("unknown board -> default", displays.preset_for_board(0x7E).id == displays.DEFAULT_PRESET)
    try:
        from shelfkit import firmware
        check("0x13 is Ganymede in firmware.BOARDS", firmware.BOARDS.get(0x13) == "Ganymede")
    except Exception as exc:  # noqa: BLE001
        check("firmware.BOARDS importable", False, exc)


def test_packing() -> None:
    print("2bpp packing")
    check("constants", (png2epd.BWRY_FRAME_BYTES, png2epd.BWRY_PLANE_BYTES,
                        png2epd.BWRY_ROW_BYTES) == (96000, 48000, 120))
    check("codes 00/01/10/11 = black/white/yellow/red",
          png2epd.BWRY_COLORS[0b00] == BLACK and png2epd.BWRY_COLORS[0b01] == WHITE
          and png2epd.BWRY_COLORS[0b10] == YELLOW and png2epd.BWRY_COLORS[0b11] == RED)
    check("pack MSB first", png2epd.pack_2bpp(bytes([0, 1, 2, 3])) == bytes([0b00011011]))
    check("pack two bytes", png2epd.pack_2bpp(bytes([3, 3, 3, 3, 1, 1, 1, 1])) == b"\xff\x55")
    data = bytes(range(256))
    check("unpack inverts pack", png2epd.pack_2bpp(png2epd.unpack_2bpp(data)) == data)

    # one native row of 4 pixels repeating black, white, yellow, red
    img = Image.new("RGB", (480, 800), WHITE)
    px = img.load()
    for x, c in enumerate((BLACK, WHITE, YELLOW, RED)):
        px[x, 0] = c
    frame = png2epd.to_bwry_frame(img)
    check("native-sized image packs to 96,000 bytes", len(frame) == 96000, len(frame))
    check("first byte = 00 01 10 11", frame[0] == 0x1B, hex(frame[0]))
    check("white is 0x55", frame[1] == 0x55 and frame[-1] == 0x55)
    for name, color, byte in (("black", BLACK, 0x00), ("white", WHITE, 0x55),
                              ("yellow", YELLOW, 0xAA), ("red", RED, 0xFF)):
        f = png2epd.to_bwry_frame(Image.new("RGB", (800, 480), color))
        check(f"solid {name} -> all 0x{byte:02X}", f == bytes([byte]) * 96000)
    transparent = Image.new("RGBA", (800, 480), (0, 0, 0, 0))
    check("transparency is white", png2epd.to_bwry_frame(transparent) == b"\x55" * 96000)
    try:
        png2epd.to_bwry_frame(Image.new("RGB", (296, 152), WHITE))
        check("a wrong size is refused", False)
    except ValueError:
        check("a wrong size is refused", True)


def test_split_and_rotation() -> None:
    print("the 48,000 + 48,000 split and the native rotation")
    # upright: left half black, right half red -> native rows 0..399 black, 400..799 red
    img = Image.new("RGB", (800, 480), RED)
    img.paste(BLACK, (0, 0, 400, 480))
    p0, p1 = png2epd.to_bwry_planes(img)
    check("two halves of 48,000 bytes", (len(p0), len(p1)) == (48000, 48000))
    check("plane 0 = native rows 0..399 (upright left half)", p0 == b"\x00" * 48000)
    check("plane 1 = native rows 400..799 (upright right half)", p1 == b"\xff" * 48000)
    # upright top-left pixel lands at native row 0, last column (clockwise turn)
    img = Image.new("RGB", (800, 480), WHITE)
    img.putpixel((0, 0), RED)
    frame = png2epd.to_bwry_frame(img)
    check("upright (0,0) -> native row 0, x 479", frame[119] == 0b01010111 and
          frame[:119] == b"\x55" * 119, hex(frame[119]))
    back = png2epd.bwry_planes_to_image(*png2epd.split_bwry(frame))
    check("planes back to the upright image", back.size == (800, 480)
          and back.getpixel((0, 0)) == RED and back.getpixel((1, 0)) == WHITE)
    native = png2epd.bwry_planes_to_image(*png2epd.split_bwry(frame), upright=False)
    check("or the native scan", native.size == (480, 800) and native.getpixel((479, 0)) == RED)
    try:
        png2epd.split_bwry(b"\0" * 95999)
        check("a short frame is refused", False)
    except ValueError:
        check("a short frame is refused", True)

    # four-colour round trip at every pixel
    src = Image.new("RGB", (800, 480))
    px = src.load()
    for y in range(480):
        for x in range(800):
            px[x, y] = png2epd.BWRY_COLORS[(x // 7 + y // 5) & 3]
    out = png2epd.bwry_planes_to_image(*png2epd.to_bwry_planes(src))
    check("palette image survives encode/decode exactly", list(out.getdata()) == list(src.getdata()))


def test_dithering() -> None:
    print("dithering")
    gray = Image.new("RGB", (800, 480), (128, 128, 128))
    t = png2epd.bwry_codes(gray, False)
    check("threshold: flat grey is one colour", len(set(t)) == 1, set(t))
    fs = png2epd.bwry_codes(gray, True)
    blacks = fs.count(0) / len(fs)
    check("floyd-steinberg: grey -> black/white mix ~50%", 0.4 < blacks < 0.6
          and fs.count(2) + fs.count(3) < len(fs) * 0.01, blacks)
    check("'floyd-steinberg' name = True", png2epd.bwry_codes(gray, "floyd-steinberg") == fs)
    b4 = png2epd.bwry_codes(gray, "bayer4")
    blacks = b4.count(0) / len(b4)
    check("bayer4: grey -> ordered black/white mix", 0.3 < blacks < 0.7, blacks)
    orange = Image.new("RGB", (800, 480), (255, 128, 0))
    oc = png2epd.bwry_codes(orange, True)
    check("floyd-steinberg: orange -> yellow + red only",
          oc.count(2) > 0 and oc.count(3) > 0 and oc.count(2) + oc.count(3) > len(oc) * 0.95,
          {k: oc.count(k) for k in range(4)})
    p0, p1 = png2epd.to_bwry_planes(orange, True)
    check("dithered planes still 48,000 each", (len(p0), len(p1)) == (48000, 48000))
    start = time.monotonic()
    png2epd.to_bwry_planes(Image.effect_noise((800, 480), 64).convert("RGB"), True)
    took = time.monotonic() - start
    check("a dithered 800x480 frame takes under 2 s", took < 2.0, f"{took:.2f} s")


def test_preview(tmp: Path) -> None:
    print("preview rendering")
    src = tmp / "wide.png"
    img = Image.new("RGB", (1600, 960), WHITE)
    img.paste(YELLOW, (0, 0, 800, 960))
    img.paste(RED, (800, 0, 1600, 480))
    img.save(src)
    r = preview.render(src, "stretch", "threshold", "vusion-7.4-bwry")
    check("render carries the display", r.display == "vusion-7.4-bwry"
          and r.size == (800, 480) and r.fitted == (800, 480), (r.display, r.size, r.fitted))
    check("no auto-rotation for the landscape preset", r.angle == 0)
    check("planes are the two BWRY halves", (len(r.bw), len(r.red)) == (48000, 48000))
    check("BWRY may go ECO-compressed too", r.compress is True)
    dev = Image.open(__import__("io").BytesIO(r.device_png))
    check("device PNG is 800x480 four-colour", dev.size == (800, 480)
          and dev.convert("RGB").getpixel((10, 10)) == YELLOW
          and dev.convert("RGB").getpixel((790, 10)) == RED
          and dev.convert("RGB").getpixel((790, 470)) == WHITE)
    check("solid colour is not midtone", r.midtone == 0.0, r.midtone)
    check("preset object accepted too",
          preview.render(src, "stretch", "threshold", displays.VUSION_74_BWRY).key == r.key)
    for d in preview.DITHERS:
        rr = preview.render(src, "contain", d, "vusion-7.4-bwry")
        check(f"{d}: renders 2 x 48,000", (len(rr.bw), len(rr.red)) == (48000, 48000))
    check("options() for the BWRY panel", preview.options("vusion-7.4-bwry")["panel"] == [800, 480])
    gray = tmp / "gray.png"
    Image.new("RGB", (800, 480), (128, 128, 128)).save(gray)
    check("grey is midtone", preview.render(gray, "stretch", "threshold",
                                            "vusion-7.4-bwry").midtone == 1.0)

    # Europa unchanged
    e = preview.render(src, "stretch", "threshold")
    check("default render is Europa's", e.display == "vusion-2.6-bwr" and e.size == (152, 296)
          and (len(e.bw), len(e.red)) == (5624, 5624) and e.compress is True and e.angle == 90)
    check("default key unchanged by the display argument",
          preview.render(src, "stretch", "threshold", "vusion-2.6-bwr").key == e.key
          and e.key != r.key)
    check("default options() still Europa", preview.options()["panel"] == [152, 296])


def test_frames() -> None:
    print("transfer frames")
    img = Image.new("RGB", (800, 480), WHITE)       # compresses brilliantly
    p0, p1 = png2epd.to_bwry_planes(img)
    msgs = list(hubhost.image_messages(p0, p1))
    check("compress=True: one native ECO file on plane 0",
          [m[0] for m in msgs] == [hubhost.OP_BEGIN, hubhost.OP_ZCHUNK, hubhost.OP_ZEND,
                                   hubhost.OP_END] and msgs[1][1] == 0 and msgs[2][1] == 0,
          [m[:4] for m in msgs])
    from shelfkit import eco
    check("and it decodes to the frame", eco.decode_bwry(msgs[1][4:]) == p0 + p1)
    msgs = list(hubhost.image_messages(p0, p1, compress=False))
    ops = {m[0] for m in msgs}
    check("compress=False: plain CHUNKs only",
          ops == {hubhost.OP_BEGIN, hubhost.OP_CHUNK, hubhost.OP_END}, ops)
    check("BEGIN first, END last", msgs[0] == bytes([1]) and msgs[-1] == bytes([3]))
    chunks = msgs[1:-1]
    rebuilt = {0: bytearray(), 1: bytearray()}
    ok = True
    for m in chunks:
        plane, off = m[1], m[2] | (m[3] << 8)
        ok &= off == len(rebuilt[plane]) and len(m) - 4 <= hubhost.CHUNK
        rebuilt[plane] += m[4:]
    check("chunks are in order, offsets within 16 bits", ok)
    check("plane 0 / plane 1 rebuild the halves", bytes(rebuilt[0]) == p0 and bytes(rebuilt[1]) == p1)
    last = [m for m in chunks if m[1] == 1][-1]
    check("last offset of plane 1 < 48,000", (last[2] | (last[3] << 8)) < 48000)
    big = hubhost.rechunk(msgs, hubhost.BIG_CHUNK)
    rb = {0: bytearray(), 1: bytearray()}
    for m in big[1:-1]:
        rb[m[1]] += m[4:]
    check("128-byte rechunk keeps both halves", bytes(rb[0]) == p0 and bytes(rb[1]) == p1)
    # Europa: a blank label still goes ECO-compressed
    bw, red = png2epd.to_planes(Image.new("RGBA", (152, 296), (255, 255, 255, 255)), False)
    ops = {m[0] for m in hubhost.image_messages(bw, red)}
    check("Europa blank label still ECO (ZCHUNK/ZEND)", hubhost.OP_ZEND in ops, ops)


def test_hubhost_cli(tmp: Path) -> None:
    print("hubhost planes_for")
    src = tmp / "cli.png"
    Image.new("RGB", (800, 480), YELLOW).save(src)
    p0, p1 = hubhost.planes_for(str(src), 0, False, "vusion-7.4-bwry")
    check("--display vusion-7.4-bwry -> BWRY halves", p0 == p1 == b"\xaa" * 48000)
    eu = tmp / "eu.png"
    Image.new("RGB", (296, 152), WHITE).save(eu)
    bw, red = hubhost.planes_for(str(eu), 90, False)
    check("default is still Europa", (len(bw), len(red)) == (5624, 5624))


def main() -> int:
    with tempfile.TemporaryDirectory() as d:
        tmp = Path(d)
        test_presets()
        test_packing()
        test_split_and_rotation()
        test_dithering()
        test_preview(tmp)
        test_frames()
        test_hubhost_cli(tmp)
    print("\nALL PASS" if not FAILED else f"\nFAILED: {', '.join(FAILED)}")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
