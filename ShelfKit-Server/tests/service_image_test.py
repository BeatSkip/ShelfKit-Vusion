"""Service labels (shelfkit/service_image.py): the four layout classes, every pixel on the
panel's own palette, a pixel-exact trip through preview.render(fit=stretch,
dither=threshold) and ECO, and app.py drawing each tag's label for its own panel.

    python tests/service_image_test.py

Same style as smoke.py: no pytest, exit code 0 = everything passed.
"""
from __future__ import annotations

import sys
import tempfile
from datetime import datetime
from io import BytesIO
from pathlib import Path

SERVER = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SERVER))

from PIL import Image  # noqa: E402

from shelfkit import displays, hubhost, preview, service_image  # noqa: E402
from shelfkit.displays import DisplayPreset  # noqa: E402

FAILED: list[str] = []

BWR = {"black": (0, 0, 0), "white": (255, 255, 255), "red": (255, 0, 0)}
# Io and Saturn/Mimas have no push preset yet: drawn at their size for the layout classes
IO = DisplayPreset("test-io-4.4-bwr", 'Io 4.4" BWR', 400, 300, BWR)
MIMAS = DisplayPreset("test-mimas-2.9-bwr", 'Mimas 2.9" BWR', 296, 128, BWR)
CASES = [   # (name, preset, board id, layout class)
    ("Ganymede", displays.VUSION_74_BWRY, 0x13, "L"),
    ("Io", IO, 0x12, "M"),
    ("Europa", displays.VUSION_26_BWR, 0x11, "S"),
    ("Mimas", MIMAS, 0x21, "XS"),
]
FW = {"version": "1.1.0", "build": 69, "text": "1.1.0-69", "avg_ua": 50, "life_days": 516}
WHEN = datetime(2026, 12, 15, 9, 30)
VARIANTS = [
    dict(alias=None, note=""),
    dict(alias="Aisle 7 / top shelf / left of the fridge doors", note="", fw=FW,
         battery={"volts": 2.98, "percent": 88, "raw": 0x2FA, "settling": False},
         poll_s=60, rssi=-71),
    dict(alias="Low", note="a long note that has to wrap over several lines and still be "
         "cut off cleanly somewhere near the end of the label " * 3,
         battery={"volts": 2.1, "percent": 9, "raw": 0x219, "settling": True},
         poll_s=3600, rssi=-104),
]


def check(name: str, ok: bool, detail=None) -> None:
    if ok:
        print(f"  PASS {name}")
    else:
        FAILED.append(name)
        print(f"  FAIL {name}" + (f"  <<< {detail}" if detail is not None else ""))


def off_palette(img: Image.Image, preset: DisplayPreset) -> set:
    allowed = set(preset.colors.values())
    return {rgb for _n, rgb in img.convert("RGB").getcolors(1 << 24) if rgb not in allowed}


def test_layouts() -> None:
    print("layout classes, sizes and palette purity")
    for name, preset, board, _cls in CASES:
        for i, v in enumerate(VARIANTS):
            img = service_image.draw(0x1A2B, v.get("alias"), v.get("note"), WHEN,
                                     v.get("fw"), v.get("battery"), display=preset,
                                     board_id=board, poll_s=v.get("poll_s"),
                                     rssi=v.get("rssi"))
            check(f"{name} #{i}: {preset.width}x{preset.height} RGB",
                  img.size == (preset.width, preset.height) and img.mode == "RGB", img.size)
            bad = off_palette(img, preset)
            check(f"{name} #{i}: every pixel on the panel palette", not bad, sorted(bad)[:6])
            used = {rgb for _n, rgb in img.getcolors(1 << 24)}
            check(f"{name} #{i}: draws in black and red", {(0, 0, 0), (255, 0, 0)} <= used)
            if "yellow" in preset.colors:
                check(f"{name} #{i}: BWRY label uses yellow", (255, 255, 0) in used)

    print("other planets, unknown boards and mismatches stay on the palette")
    for board in (None, 0x14, 0x20, 0x26, 0x31, 0x41, 0x51, 0x7F, 0xA1):
        for preset in (displays.VUSION_26_BWR, displays.VUSION_74_BWRY, IO, MIMAS):
            img = service_image.draw(0x0101, "x", "y", WHEN, display=preset, board_id=board)
            bad = off_palette(img, preset)
            label = "None" if board is None else f"0x{board:02X}"
            check(f"board {label} on {preset.width}x{preset.height}",
                  img.size == (preset.width, preset.height) and not bad, sorted(bad)[:4])

    print("defaults")
    img = service_image.draw(0x0101)
    check("no display, no board: Europa 152x296", img.size == (152, 296))
    img = service_image.draw(0x0101, board_id=0x13)
    check("board 0x13 alone picks the 800x480 panel", img.size == (800, 480))
    img = service_image.draw(0x0101, display="vusion-7.4-bwry")
    check("display given as a preset id", img.size == (800, 480))
    meta = service_image.board_meta(0x13)
    check("Ganymede is Jupiter's third moon",
          (meta.planet, meta.moon, meta.orbit_index) == ("Jupiter", "Ganymede", 2))
    check("board_meta falls back from the display",
          service_image.board_meta(None, displays.VUSION_74_BWRY).moon == "Ganymede")


def test_pipeline(tmp: Path) -> None:
    print("preview.render(stretch, threshold) and ECO")
    for name, preset, board, _cls in CASES[0], CASES[2]:
        path = service_image.write(tmp / f"svc-{name}.png", 0x1A2B, "Shelf 4", "note", WHEN,
                                   FW, {"volts": 3.0, "percent": 95},
                                   display=preset, board_id=board, poll_s=300, rssi=-60)
        with Image.open(path) as opened:
            src = opened.convert("RGB")
        r = preview.render(path, "stretch", "threshold", preset)
        check(f"{name}: no rotation, no scaling",
              r.angle == 0 and r.source == r.fitted == (preset.width, preset.height),
              (r.angle, r.source, r.fitted))
        device = Image.open(BytesIO(r.device_png)).convert("RGB")
        same = device.tobytes() == src.tobytes()
        check(f"{name}: the on-glass frame equals the label pixel for pixel", same)
        plane = preset.width * preset.height // 8
        if preset.encoding == "bwry":
            check(f"{name}: two 2bpp halves of 48,000 bytes",
                  len(r.bw) == len(r.red) == preset.width * preset.height * 2 // 8 // 2)
        else:
            check(f"{name}: two 1bpp planes of {plane} bytes",
                  len(r.bw) == len(r.red) == plane)
        frames = list(hubhost.image_messages(r.bw, r.red, compress=r.compress))
        zchunks = [f for f in frames if f[0] == hubhost.OP_ZCHUNK]
        plain = [f for f in frames if f[0] == hubhost.OP_CHUNK]
        size = sum(len(f) for f in frames)
        check(f"{name}: ECO-compressed (ZCHUNK, no plain chunks)", zchunks and not plain,
              (len(zchunks), len(plain)))
        limit = 9000 if preset.encoding == "bwry" else 3000
        check(f"{name}: compressed transfer {size} B < {limit} B", size < limit, size)
        check(f"{name}: every frame <= SL_MAX_PAYLOAD (32)", max(map(len, frames)) <= 32)


def test_imports() -> None:
    print("names hub_display.py and stats_image.py import")
    from shelfkit.service_image import BLACK, HEIGHT, RED, WHITE, WIDTH, _fits, _font
    check("WIDTH x HEIGHT is Europa's 152x296", (WIDTH, HEIGHT) == (152, 296))
    check("colours", (BLACK, WHITE, RED) == ((0, 0, 0), (255, 255, 255), (255, 0, 0)))
    f = _font(12)
    check("_font and _fits", _fits("a" * 200, f, 50).endswith("...")
          and f.getlength(_fits("a" * 200, f, 50)) <= 50)
    from shelfkit import hub_display, stats_image  # noqa: F401
    check("hub_display and stats_image import", True)


def test_app(tmp: Path) -> None:
    print("app.py: each tag's label for its own panel")
    from shelfkit import app as app_mod
    from shelfkit.serial_link import PortSpec

    calls = []
    real = service_image.write

    def spy(path, node_id, *args, **kwargs):
        calls.append((node_id, kwargs))
        return real(path, node_id, *args, **kwargs)

    old_root = app_mod.REPO_ROOT
    app_mod.REPO_ROOT = tmp                      # labels land in tmp, not data/service
    service_image.write = spy
    try:
        a = app_mod.App([PortSpec("hub", "SVCTEST")], False, store=None)
        gany, euro, old = 0x0213, 0x0111, 0x0100
        a.tag_meta[gany] = {"alias": "G", "notes": "n", "board": 0x13, "poll_s": 60}
        a.tag_meta[euro] = {"alias": "E", "notes": None, "board": 0x11}
        a.tag_meta[old] = {"alias": None, "notes": None}
        a._on_line(a.hub_key(), "POLL src=0213 seq=1a rssi=-71 up=40s att=0 hubrssi=-55 "
                                "board=13")
        check("the poll's rssi is kept (not hubrssi)", a.tag_meta[gany].get("rssi") == -71,
              a.tag_meta[gany].get("rssi"))

        for addr, display, board, size in ((gany, "vusion-7.4-bwry", 0x13, (800, 480)),
                                           (euro, "vusion-2.6-bwr", 0x11, (152, 296)),
                                           (old, "vusion-2.6-bwr", None, (152, 296))):
            calls.clear()
            r = a.enqueue("service", addr, "service label")
            job = next((j for j in a.queue if j["addr"] == addr and j["kind"] == "service"), None)
            kw = calls[0][1] if calls else {}
            check(f"{addr:04X}: queued service label passes display {display}",
                  kw.get("display") == display, kw)
            check(f"{addr:04X}: ... and board_id, poll_s, rssi",
                  kw.get("board_id") == board and "poll_s" in kw and "rssi" in kw, kw)
            if addr == gany:
                check("Ganymede: poll_s and rssi values",
                      kw.get("poll_s") == 60 and kw.get("rssi") == -71, kw)
            staged = job and job["params"].get("staged")
            rendered = staged and preview.cached(staged[1])
            check(f"{addr:04X}: staged at {size[0]}x{size[1]}, stretch + threshold",
                  rendered is not None and rendered.fitted == size and rendered.angle == 0
                  and rendered.display == display, r)
            check(f"{addr:04X}: staged frames are ECO-compressed",
                  bool(staged) and any(f[0] == hubhost.OP_ZCHUNK for f in staged[0]))

            calls.clear()
            a.service_image(addr)                # draws, then fails on the closed port
            kw = calls[0][1] if calls else {}
            check(f"{addr:04X}: Service label action passes display + board_id",
                  kw.get("display") == display and kw.get("board_id") == board, kw)
            with Image.open(tmp / "ShelfKit-Server" / "data" / "service"
                            / f"service-{addr:04X}.png") as label:
                check(f"{addr:04X}: label file is {size[0]}x{size[1]}", label.size == size)
    finally:
        service_image.write = real
        app_mod.REPO_ROOT = old_root


def main() -> int:
    with tempfile.TemporaryDirectory() as folder:
        tmp = Path(folder)
        test_layouts()
        test_pipeline(tmp)
        test_imports()
        test_app(tmp)
    print("ALL PASS" if not FAILED else f"FAILED: {', '.join(FAILED)}")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
