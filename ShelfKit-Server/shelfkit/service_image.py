"""Service labels: responsive, planet-and-moon e-ink identity tags for every panel size.

Every ShelfKit tag belongs to a planet (manufacturer, high nibble of board_id) and a moon
(tag model, low nibble). The service label renders a crisp 1-bit orbital emblem showing
the planet and highlighting that specific moon in orbit, paired with the tag's wireless ID,
alias, notes, firmware, battery, and colour calibration swatches.

Four layout classes adapt cleanly to any display preset (`displays.DisplayPreset`):
  * Class L  (width >= 600, landscape): e.g. Ganymede 800x480 7.4" BWRY
  * Class M  (300 <= width < 600, height >= 200): e.g. Io 400x300 4.4" BWR
  * Class S  (width < 300, portrait): e.g. Europa 152x296 2.6" BWR (default)
  * Class XS (height < 200, short landscape): e.g. Saturn / Mimas 296x128 2.9" BWR

Everything is drawn strictly on the panel's own colour palette with anti-aliasing off
(`fontmode = "1"`), hinted fonts, and whole-pixel geometry so the render pipeline never
introduces dithering haze and ECO chain-coding compresses labels ~15-25x.
"""

from __future__ import annotations

import math
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path
from typing import Iterable

from PIL import Image, ImageDraw, ImageFont

try:
    from . import displays
except ImportError:                 # run as a standalone script
    import displays

WIDTH, HEIGHT = 152, 296
MARGIN = 6
RED = (255, 0, 0)
YELLOW = (255, 255, 0)
BLACK = (0, 0, 0)
WHITE = (255, 255, 255)
FONT_DIRS = (Path(r"C:\Windows\Fonts"), Path("/usr/share/fonts/truetype/dejavu"),
             Path("/usr/share/fonts/TTF"))
MONO_FONTS = ("consolab.ttf", "consola.ttf", "DejaVuSansMono-Bold.ttf", "DejaVuSansMono.ttf")
SANS_FONTS = ("tahomabd.ttf", "arialbd.ttf", "DejaVuSans-Bold.ttf")
TEXT_FONTS = ("tahoma.ttf", "arial.ttf", "DejaVuSans.ttf")


# ── Fleet planet & moon metadata (kept in step with shelfboard.h) ─────────────

@dataclass(frozen=True)
class BoardMeta:
    board_id: int
    planet: str          # "Jupiter", "Saturn", "Uranus", "Neptune", "Mars", "Unknown"
    moon: str            # "Europa", "Io", "Ganymede", "Mimas", ...
    brand: str           # "SES-imagotag", "SoluM", ...
    orbit_index: int     # 0-based active moon rank among the planet's moons
    moons: tuple[str, ...]
    short_spec: str      # concise hardware line for Class M/L headers
    mcu_spec: str        # e.g. "EFR32FG22"
    radio_spec: str      # e.g. "802.15.4 ch 25"
    hub_name: str        # e.g. "Juno"
    pcb_name: str        # e.g. "RFRTx026D"
    storage_spec: str    # e.g. "W25Q80 1MB · NTAG"


_PLANETS: dict[int, tuple[str, str, tuple[str, ...]]] = {
    0x10: ("Jupiter", "SES-imagotag", ("Io", "Europa", "Ganymede", "Callisto")),
    0x20: ("Saturn",  "SoluM",        ("Mimas", "Enceladus", "Tethys", "Dione", "Rhea", "Titan")),
    0x30: ("Uranus",  "Hanshow",      ("Miranda", "Ariel", "Umbriel", "Titania", "Oberon")),
    0x40: ("Neptune", "Pricer",       ("Proteus", "Triton")),
    0x50: ("Mars",    "ShelfKit DIY", ("Phobos", "Deimos")),
}

_BOARDS: dict[int, BoardMeta] = {
    0x11: BoardMeta(0x11, "Jupiter", "Europa",   "SES-imagotag", 1,
                    ("Io", "Europa", "Ganymede", "Callisto"),
                    '2.6" · 868M', "AX8052F143", "868 MHz FSK", "Galileo", "UU340", "128KB · NTAG"),
    0x12: BoardMeta(0x12, "Jupiter", "Io",       "SES-imagotag", 0,
                    ("Io", "Europa", "Ganymede", "Callisto"),
                    '4.4" BWR · 2.4G MSK', "CC2510 + LPC1114", "2.4G MSK ch 125", "Voyager", "RFRTx006H", "SPI Flash"),
    0x13: BoardMeta(0x13, "Jupiter", "Ganymede", "SES-imagotag", 2,
                    ("Io", "Europa", "Ganymede", "Callisto"),
                    '7.4" BWRY · 800x480 · EFR32FG22 · 802.15.4 ch 25',
                    "EFR32FG22", "802.15.4 ch 25", "Juno", "RFRTx026D", "W25Q80 1MB · NTAG"),
    0x14: BoardMeta(0x14, "Jupiter", "Callisto", "SES-imagotag", 3,
                    ("Io", "Europa", "Ganymede", "Callisto"),
                    "SES-imagotag", "TBD", "TBD", "TBD", "TBD", "SPI Flash"),
    0x20: BoardMeta(0x20, "Saturn",  "Saturn",   "SoluM", 0,
                    ("Mimas", "Enceladus", "Tethys", "Dione", "Rhea", "Titan"),
                    "SoluM ZBS243 · 802.15.4", "ZBS243", "802.15.4 ch 25", "Juno", "ZBS243", "SPI Flash"),
    0x21: BoardMeta(0x21, "Saturn",  "Mimas",    "SoluM", 0,
                    ("Mimas", "Enceladus", "Tethys", "Dione", "Rhea", "Titan"),
                    '2.9" BWR · ZBS243', "ZBS243", "802.15.4 ch 25", "Juno", "ZBS243", "SPI Flash"),
    0x22: BoardMeta(0x22, "Saturn",  "Enceladus", "SoluM", 1,
                    ("Mimas", "Enceladus", "Tethys", "Dione", "Rhea", "Titan"),
                    "SoluM ZBS243", "ZBS243", "802.15.4 ch 25", "Juno", "ZBS243", "SPI Flash"),
    0x23: BoardMeta(0x23, "Saturn",  "Tethys",   "SoluM", 2,
                    ("Mimas", "Enceladus", "Tethys", "Dione", "Rhea", "Titan"),
                    "SoluM ZBS243", "ZBS243", "802.15.4 ch 25", "Juno", "ZBS243", "SPI Flash"),
    0x24: BoardMeta(0x24, "Saturn",  "Dione",    "SoluM", 3,
                    ("Mimas", "Enceladus", "Tethys", "Dione", "Rhea", "Titan"),
                    "SoluM ZBS243", "ZBS243", "802.15.4 ch 25", "Juno", "ZBS243", "SPI Flash"),
    0x25: BoardMeta(0x25, "Saturn",  "Rhea",     "SoluM", 4,
                    ("Mimas", "Enceladus", "Tethys", "Dione", "Rhea", "Titan"),
                    "SoluM ZBS243", "ZBS243", "802.15.4 ch 25", "Juno", "ZBS243", "SPI Flash"),
    0x26: BoardMeta(0x26, "Saturn",  "Titan",    "SoluM", 5,
                    ("Mimas", "Enceladus", "Tethys", "Dione", "Rhea", "Titan"),
                    "SoluM ZBS243", "ZBS243", "802.15.4 ch 25", "Juno", "ZBS243", "SPI Flash"),
}


def board_meta(board_id: int | None, display: displays.DisplayPreset | None = None) -> BoardMeta:
    """Resolve planet/moon metadata from a board id (with safe fallback from display)."""
    if board_id is None and display is not None:
        if display.id == displays.VUSION_74_BWRY.id:
            board_id = 0x13
        elif display.id == displays.VUSION_26_BWR.id:
            board_id = 0x11
    if board_id is None:
        board_id = 0x11
    if board_id in _BOARDS:
        return _BOARDS[board_id]
    hi = board_id & 0xF0
    lo = board_id & 0x0F
    if hi in _PLANETS:
        planet, brand, moons = _PLANETS[hi]
        idx = max(0, min(len(moons) - 1, lo - 1)) if lo else 0
        moon = moons[idx] if lo else planet
        return BoardMeta(board_id, planet, moon, brand, idx, moons,
                         f"{brand} · 0x{board_id:02X}", "", "", "", f"0x{board_id:02X}", "")
    return BoardMeta(board_id, "Fleet", f"Tag 0x{board_id:02X}", "ShelfKit", 0, ("Tag",),
                     f"0x{board_id:02X}", "", "", "", f"0x{board_id:02X}", "")


# ── Fonts and text helpers ────────────────────────────────────────────────────

def font(size: int, mono: bool = False, bold: bool = True) -> ImageFont.ImageFont:
    """A hinted scalable font if one can be found, else Pillow's built-in one."""
    for name in MONO_FONTS if mono else SANS_FONTS if bold else TEXT_FONTS:
        for folder in FONT_DIRS:
            path = folder / name
            if path.is_file():
                try:    # BASIC layout: whole-pixel advances, no kerning blur
                    return ImageFont.truetype(str(path), size,
                                              layout_engine=ImageFont.Layout.BASIC)
                except OSError:
                    continue
    try:                        # Pillow >= 10.1 can scale the built-in font
        return ImageFont.load_default(size=size)
    except TypeError:           # older Pillow: the fixed bitmap font
        return ImageFont.load_default()


_font = font        # kept for hub_display.py and stats_image.py


def _fits(text: str, fnt: ImageFont.ImageFont, limit: int) -> str:
    """Clip text to a width, with an ellipsis when it had to be shortened."""
    if fnt.getlength(text) <= limit:
        return text
    while text and fnt.getlength(text + "...") > limit:
        text = text[:-1]
    return text + "..."


def _wrap(text: str, fnt: ImageFont.ImageFont, limit: int, max_lines: int) -> list[str]:
    words, lines, current = text.split(), [], ""
    for word in words:
        candidate = f"{current} {word}".strip()
        if fnt.getlength(candidate) <= limit:
            current = candidate
            continue
        if current:
            lines.append(current)
        current = word
        if len(lines) == max_lines:
            break
    if current and len(lines) < max_lines:
        lines.append(current)
    if len(lines) == max_lines and fnt.getlength(" ".join(words)) > sum(
            fnt.getlength(line) + fnt.getlength(" ") for line in lines):
        lines[-1] = _fits(lines[-1] + " ...", fnt, limit)
    return lines


def _centre(draw: ImageDraw.ImageDraw, cx: int, y: int, text: str, fnt, fill=BLACK) -> None:
    x = cx - int(fnt.getlength(text)) // 2
    draw.text((x, y), text, font=fnt, fill=fill)


def _right(draw: ImageDraw.ImageDraw, y: int, text: str, fnt, right: int, fill=BLACK) -> int:
    x = right - int(fnt.getlength(text))
    draw.text((x, y), text, font=fnt, fill=fill)
    return x


def _battery(draw: ImageDraw.ImageDraw, x: int, y: int, percent: int,
             w: int = 22, h: int = 10, fg=BLACK, low=RED) -> None:
    """Crisp battery symbol, filled in proportion to charge (red when < 20%)."""
    bw = w - 2
    draw.rectangle([x, y, x + bw - 1, y + h - 1], outline=fg, width=1)
    cap_h = max(3, h // 2)
    cap_y = y + (h - cap_h) // 2
    draw.rectangle([x + bw, cap_y, x + w - 1, cap_y + cap_h - 1], fill=fg)
    inner_w = bw - 4
    fill = max(0, min(100, percent)) * inner_w // 100
    if fill:
        draw.rectangle([x + 2, y + 2, x + 1 + fill, y + h - 3],
                       fill=low if percent < 20 else fg)


# ── Crisp 1-bit orbital planet + moon graphic primitives ─────────────────────

def _rot_ellipse_pt(cx: float, cy: float, rx: float, ry: float,
                    tilt_deg: float, theta_deg: float) -> tuple[int, int]:
    t = math.radians(theta_deg)
    a = math.radians(tilt_deg)
    ex = rx * math.cos(t)
    ey = ry * math.sin(t)
    x = cx + ex * math.cos(a) - ey * math.sin(a)
    y = cy + ex * math.sin(a) + ey * math.cos(a)
    return int(round(x)), int(round(y))


def _draw_orbit(draw: ImageDraw.ImageDraw, cx: float, cy: float, rx: float, ry: float,
                tilt_deg: float, color, width: int = 1, dashed: bool = False,
                arc_range: tuple[float, float] = (0.0, 360.0)) -> None:
    """Draw a crisp 1-bit rotated ellipse or arc (solid or cleanly dashed)."""
    start_d, end_d = arc_range
    steps = max(48, int((rx + ry) * 1.4))
    prev = None
    for i in range(steps + 1):
        deg = start_d + (end_d - start_d) * i / steps
        pt = _rot_ellipse_pt(cx, cy, rx, ry, tilt_deg, deg)
        if dashed and ((i // 3) % 2 == 1):
            prev = None
            continue
        if prev is not None and prev != pt:
            draw.line([prev, pt], fill=color, width=width)
        prev = pt


def _draw_circle_clipped_band(img: Image.Image, cx: int, cy: int, r: int,
                              y0: int, y1: int, color) -> None:
    """Fill a horizontal band [y0..y1] strictly inside circle (cx, cy, r)."""
    px = img.load()
    w, h = img.size
    r2 = r * r
    for y in range(max(0, y0), min(h, y1 + 1)):
        dy = y - cy
        rem = r2 - dy * dy
        if rem <= 0:
            continue
        dx = int(math.isqrt(rem))
        for x in range(max(0, cx - dx), min(w, cx + dx + 1)):
            px[x, y] = color


def _draw_planet_disk(img: Image.Image, draw: ImageDraw.ImageDraw,
                      meta: BoardMeta, cx: int, cy: int, r: int,
                      fg=BLACK, bg=WHITE, accent=RED, hi=YELLOW,
                      has_yellow: bool = False) -> None:
    """Draw the crisp 1-bit planet body at (cx, cy) with radius r."""
    p = meta.planet
    if p == "Jupiter":
        draw.ellipse([cx - r, cy - r, cx + r, cy + r], fill=fg)
        # Distinct horizontal atmospheric bands clipped to the disk
        b1 = max(2, r // 5)
        stripe2 = hi if has_yellow else bg
        _draw_circle_clipped_band(img, cx, cy, r - 1, cy - int(r * 0.62), cy - int(r * 0.62) + b1, bg)
        _draw_circle_clipped_band(img, cx, cy, r - 1, cy - int(r * 0.18), cy - int(r * 0.18) + b1 + 1, stripe2)
        _draw_circle_clipped_band(img, cx, cy, r - 1, cy + int(r * 0.28), cy + int(r * 0.28) + b1, bg)
        if r >= 22 and has_yellow:
            _draw_circle_clipped_band(img, cx, cy, r - 1, cy + int(r * 0.58), cy + int(r * 0.58) + max(2, b1 - 1), stripe2)
        # Outer rim
        rim_w = 2 if r >= 20 else 1
        draw.ellipse([cx - r, cy - r, cx + r, cy + r], outline=fg, width=rim_w)
        # Great Red Spot in lower-right southern band
        grx = max(3, int(r * 0.28))
        gry = max(2, int(r * 0.18))
        gx = cx + int(r * 0.36)
        gy = cy + int(r * 0.24)
        if r >= 20:
            draw.ellipse([gx - grx - 1, gy - gry - 1, gx + grx + 1, gy + gry + 1], fill=bg)
        draw.ellipse([gx - grx, gy - gry, gx + grx, gy + gry], fill=accent)

    elif p == "Saturn":
        # Back half of rings
        rw = max(2, r // 5)
        _draw_orbit(draw, cx, cy, r * 2.15, r * 0.62, -18, fg, width=rw + 1, arc_range=(180, 360))
        if r >= 14:
            _draw_orbit(draw, cx, cy, r * 2.15, r * 0.62, -18, bg, width=1, arc_range=(180, 360))
        # Planet disk with single crisp equatorial band
        draw.ellipse([cx - r, cy - r, cx + r, cy + r], fill=fg)
        _draw_circle_clipped_band(img, cx, cy, r - 1, cy - max(1, r // 6), cy + max(1, r // 6), bg)
        draw.ellipse([cx - r, cy - r, cx + r, cy + r], outline=fg, width=1)
        # Front half of rings crossing in front of the planet
        _draw_orbit(draw, cx, cy, r * 2.15, r * 0.62, -18, fg, width=rw + 1, arc_range=(0, 180))
        _draw_orbit(draw, cx, cy, r * 2.15, r * 0.62, -18, accent, width=max(1, rw - 1), arc_range=(5, 175))

    elif p == "Uranus":
        _draw_orbit(draw, cx, cy, r * 0.65, r * 1.95, 14, fg, width=max(1, r // 10), arc_range=(90, 270))
        draw.ellipse([cx - r, cy - r, cx + r, cy + r], fill=fg)
        draw.ellipse([cx - r // 2, cy - r // 2, cx + r // 2, cy + r // 2], outline=bg, width=1)
        _draw_orbit(draw, cx, cy, r * 0.65, r * 1.95, 14, accent, width=max(1, r // 9), arc_range=(-90, 90))

    elif p == "Neptune":
        draw.ellipse([cx - r, cy - r, cx + r, cy + r], fill=fg)
        _draw_circle_clipped_band(img, cx, cy, r - 1, cy - r // 3, cy - r // 3 + max(1, r // 7), bg)
        _draw_circle_clipped_band(img, cx, cy, r - 1, cy + r // 4, cy + r // 4 + max(1, r // 7), bg)
        draw.ellipse([cx - r, cy - r, cx + r, cy + r], outline=fg, width=1)

    elif p == "Mars":
        draw.ellipse([cx - r, cy - r, cx + r, cy + r], fill=accent, outline=fg, width=2 if r >= 16 else 1)
        _draw_circle_clipped_band(img, cx, cy, r - 1, cy - r, cy - int(r * 0.65), bg)
        draw.ellipse([cx - r, cy - r, cx + r, cy + r], outline=fg, width=2 if r >= 16 else 1)

    else:
        draw.ellipse([cx - r, cy - r, cx + r, cy + r], fill=fg)
        draw.ellipse([cx - r // 2, cy - r // 2, cx + r // 2, cy + r // 2], fill=bg)


def draw_planet_moon_emblem(
    img: Image.Image,
    draw: ImageDraw.ImageDraw,
    meta: BoardMeta,
    cx: int,
    cy: int,
    planet_r: int,
    *,
    detailed: bool = False,
    inverted: bool = False,
    has_yellow: bool = False,
    moon_callout: bool = False,
) -> None:
    """Draw the complete Planet + Moon orbital emblem centered at (cx, cy)."""
    fg = WHITE if inverted else BLACK
    bg = BLACK if inverted else WHITE
    accent = RED
    hi = YELLOW if has_yellow else bg

    tilt = -12 if meta.planet != "Neptune" else 10
    if detailed and len(meta.moons) >= 2:
        # Multi-orbit diagram (Class L / Class M) showing sibling moons + active moon
        n_orbits = min(4, len(meta.moons))
        angles = (165, -24, 18, 152)
        radii_x = [planet_r * (1.55 + 0.55 * i) for i in range(n_orbits)]
        radii_y = [rx * 0.34 for rx in radii_x]
        active = min(meta.orbit_index, n_orbits - 1)

        # 1. Back arcs of all orbits
        for i in range(n_orbits):
            is_act = (i == active)
            _draw_orbit(draw, cx, cy, radii_x[i], radii_y[i], tilt,
                        accent if (is_act and not has_yellow) else fg,
                        width=2 if is_act else 1, dashed=not is_act,
                        arc_range=(180, 360))

        # 2. Planet disk in center
        _draw_planet_disk(img, draw, meta, cx, cy, planet_r,
                          fg=fg, bg=bg, accent=accent, hi=hi, has_yellow=has_yellow)

        # 3. Front arcs of all orbits
        for i in range(n_orbits):
            is_act = (i == active)
            _draw_orbit(draw, cx, cy, radii_x[i], radii_y[i], tilt,
                        accent if (is_act and not has_yellow) else fg,
                        width=2 if is_act else 1, dashed=not is_act,
                        arc_range=(0, 180))

        # 4. Sibling moon dots + active moon highlight
        lbl_f = _font(11 if planet_r >= 30 else 10, mono=True, bold=True)
        for i in range(n_orbits):
            mx, my = _rot_ellipse_pt(cx, cy, radii_x[i], radii_y[i], tilt, angles[i])
            if i == active:
                mr = max(5, planet_r // 3)
                # Halo ring
                draw.ellipse([mx - mr - 3, my - mr - 3, mx + mr + 3, my + mr + 3], fill=bg)
                if planet_r >= 28:
                    draw.ellipse([mx - mr - 3, my - mr - 3, mx + mr + 3, my + mr + 3], outline=accent, width=2)
                draw.ellipse([mx - mr, my - mr, mx + mr, my + mr], fill=accent)
                if has_yellow and mr >= 6:
                    ir = max(3, mr // 2)
                    draw.ellipse([mx - ir, my - ir, mx + ir, my + ir], fill=YELLOW)
                if moon_callout:
                    tag_w = max(84, int(_font(13).getlength(meta.moon.upper())) + 18)
                    tag_y = my + mr + 20
                    draw.line([mx, my + mr + 4, mx, tag_y], fill=accent, width=2)
                    tx0 = mx - tag_w // 2
                    draw.rectangle([tx0, tag_y, tx0 + tag_w, tag_y + 22], fill=accent)
                    _centre(draw, mx, tag_y + 4, meta.moon.upper(), _font(13), WHITE)
                elif planet_r >= 18:
                    mw = int(lbl_f.getlength(meta.moon.upper()))
                    draw.rectangle([mx - mw // 2 - 2, my + mr + 2, mx + mw // 2 + 2, my + mr + 14], fill=bg)
                    _centre(draw, mx, my + mr + 3, meta.moon.upper(), lbl_f, accent)
            else:
                sr = 3 if planet_r >= 28 else 2
                draw.ellipse([mx - sr - 1, my - sr - 1, mx + sr + 1, my + sr + 1], fill=bg)
                if i == 3:
                    draw.ellipse([mx - sr, my - sr, mx + sr, my + sr], fill=bg, outline=fg, width=2)
                else:
                    draw.ellipse([mx - sr, my - sr, mx + sr, my + sr], fill=fg)
                if planet_r >= 30:
                    abbr = meta.moons[i][:3].upper() if len(meta.moons[i]) > 3 else meta.moons[i].upper()
                    dy = -17 if angles[i] < 0 else 7
                    dx = -10 if mx < cx else 6
                    aw = int(lbl_f.getlength(abbr))
                    lx, ly = mx + dx, my + dy
                    draw.rectangle([lx - 2, ly - 1, lx + aw + 2, ly + 12], fill=bg)
                    draw.text((lx, ly), abbr, font=lbl_f, fill=fg)
    else:
        # Compact single-orbit emblem (Class S / Class XS)
        rx = planet_r * 2.15
        ry = planet_r * 0.80
        if meta.planet != "Saturn":
            _draw_orbit(draw, cx, cy, rx, ry, tilt, fg, width=1, dashed=True, arc_range=(180, 360))
        _draw_planet_disk(img, draw, meta, cx, cy, planet_r,
                          fg=fg, bg=bg, accent=accent, hi=hi, has_yellow=has_yellow)
        if meta.planet != "Saturn":
            _draw_orbit(draw, cx, cy, rx, ry, tilt, fg, width=1, dashed=True, arc_range=(0, 180))
        # Sibling dot on far side
        sx, sy = _rot_ellipse_pt(cx, cy, rx, ry, tilt, 165)
        draw.ellipse([sx - 1, sy - 1, sx + 1, sy + 1], fill=fg)
        # Highlighted active moon on upper-right orbit
        angle = (-28 if meta.planet == "Saturn" else -8)
        mx, my = _rot_ellipse_pt(cx, cy, rx, ry, tilt, angle)
        mr = max(3, planet_r // 3)
        draw.ellipse([mx - mr - 1, my - mr - 1, mx + mr + 1, my + mr + 1], fill=bg)
        draw.ellipse([mx - mr, my - mr, mx + mr, my + mr], fill=accent)


def _palette_swatches(display: displays.DisplayPreset) -> tuple[list[tuple[str, tuple[int, int, int]]], str]:
    """Ordered (label, rgb) swatches and legend string from the display's palette."""
    order = ("black", "white", "yellow", "red", "blue", "green", "orange")
    codes = {"black": "B", "white": "W", "yellow": "Y", "red": "R",
             "blue": "Bl", "green": "G", "orange": "O"}
    swatches = []
    legend = []
    for name in order:
        if name in display.colors:
            swatches.append((name, display.colors[name]))
            legend.append(codes[name])
    if not swatches:
        swatches = [("black", BLACK), ("white", WHITE), ("red", RED)]
        legend = ["B", "W", "R"]
    return swatches, "/".join(legend)


# ── Layout Class L: Large Landscape (>= 600 px wide, e.g. Ganymede 800x480) ──

def _draw_class_l(
    w: int, h: int, display: displays.DisplayPreset, meta: BoardMeta,
    node_id: int, alias: str | None, note: str | None, when: datetime,
    fw: dict | None, battery: dict | None, poll_s: int | None, rssi: int | None,
) -> Image.Image:
    has_y = "yellow" in display.colors
    hi = YELLOW if has_y else RED
    hi_text = BLACK if has_y else WHITE

    img = Image.new("RGB", (w, h), WHITE)
    d = ImageDraw.Draw(img)
    d.fontmode = "1"
    d.rectangle([0, 0, w - 1, h - 1], outline=BLACK, width=3)

    # Top header bar
    hdr_h = 62
    d.rectangle([3, 3, w - 4, 3 + hdr_h], fill=BLACK)
    d.rectangle([3, 3 + hdr_h, w - 4, 3 + hdr_h + 6], fill=hi)

    d.text((22, 16), "ShelfKit", font=_font(30), fill=YELLOW if has_y else WHITE)
    d.text((162, 27), "SERVICE TAG", font=_font(15, mono=True, bold=False), fill=WHITE)

    # Centre TOP orientation mark
    cx_mid = w // 2
    d.polygon([(cx_mid, 12), (cx_mid + 10, 28), (cx_mid - 10, 28)], fill=WHITE)
    _centre(d, cx_mid, 34, "TOP", _font(13), WHITE)

    # Right Planet / Moon breadcrumb + Board ID pill
    pill_w = 76
    pill_x = w - 18 - pill_w
    d.rectangle([pill_x, 16, pill_x + pill_w, 50], fill=RED)
    _centre(d, pill_x + pill_w // 2, 23, f"0x{meta.board_id:02X}", _font(18, mono=True), WHITE)
    _right(d, 13, meta.moon.upper(), _font(20), pill_x - 14, fill=WHITE)
    _right(d, 38, f"{meta.planet.upper()} SYSTEM", _font(13, mono=True, bold=False),
           pill_x - 14, fill=YELLOW if has_y else WHITE)

    # Vertical split
    split_x = int(w * 0.415)
    body_top = 3 + hdr_h + 6
    foot_y = h - 62
    d.line([split_x, body_top, split_x, foot_y], fill=BLACK, width=2)

    # Left hero column: Planet label + big orbital illustration
    d.text((22, body_top + 10), meta.planet.upper(), font=_font(15), fill=BLACK)
    d.text((22, body_top + 28), meta.brand, font=_font(12, mono=True, bold=False), fill=BLACK)

    orb_cx = split_x // 2
    orb_cy = body_top + 102
    draw_planet_moon_emblem(
        img, d, meta, orb_cx, orb_cy, planet_r=36,
        detailed=True, has_yellow=has_y, moon_callout=True,
    )

    # Divider under emblem
    id_top = body_top + 196
    d.line([18, id_top, split_x - 18, id_top], fill=BLACK, width=2)
    _centre(d, orb_cx, id_top + 8, "WIRELESS ID", _font(13), BLACK)
    _centre(d, orb_cx, id_top + 26, f"{node_id:04X}", _font(68, mono=True), BLACK)

    # Alias bar
    alias_text = (alias or f"{meta.moon}-{node_id:04X}").strip()
    ay = foot_y - 46
    d.rectangle([18, ay, split_x - 18, ay + 36], fill=hi, outline=BLACK, width=2)
    af = _font(18)
    _centre(d, orb_cx, ay + 7, _fits(alias_text, af, split_x - 48), af, hi_text)

    # Right column: hardware spec bar + 2x2 telemetry cards + notes
    rx0 = split_x + 18
    rx1 = w - 18
    rw = rx1 - rx0

    d.rectangle([rx0, body_top + 14, rx1, body_top + 46], fill=BLACK)
    spec_f = _font(14, mono=True, bold=False)
    d.text((rx0 + 12, body_top + 22), _fits(meta.short_spec, spec_f, rw - 24), font=spec_f, fill=WHITE)

    # 2x2 Cards
    gap = 14
    cw = (rw - gap) // 2
    c1_y = body_top + 60
    c1_h = 84
    c2_y = c1_y + c1_h + 12
    c2_h = 72

    # Card 1: Firmware
    d.rectangle([rx0, c1_y, rx0 + cw, c1_y + c1_h], outline=BLACK, width=2)
    d.rectangle([rx0, c1_y, rx0 + cw, c1_y + 24], fill=hi, outline=BLACK, width=2)
    d.text((rx0 + 10, c1_y + 4), "FIRMWARE", font=_font(13), fill=hi_text)
    fw_str = f"{fw['version']}-{fw['build']}" if fw else "not reported"
    d.text((rx0 + 10, c1_y + 32), _fits(fw_str, _font(22, mono=True), cw - 20), font=_font(22, mono=True), fill=BLACK)
    sub_fw = "ECO multi-colour" if display.encoding == "bwry" else "ECO chain-code"
    d.text((rx0 + 10, c1_y + 62), sub_fw, font=_font(12, mono=True, bold=False), fill=BLACK)

    # Card 2: Battery
    bx0 = rx0 + cw + gap
    d.rectangle([bx0, c1_y, rx1, c1_y + c1_h], outline=BLACK, width=2)
    d.rectangle([bx0, c1_y, rx1, c1_y + 24], fill=hi, outline=BLACK, width=2)
    d.text((bx0 + 10, c1_y + 4), "BATTERY", font=_font(13), fill=hi_text)
    if battery:
        d.text((bx0 + 10, c1_y + 32), f"{battery['volts']:.2f} V", font=_font(22, mono=True), fill=BLACK)
        _battery(d, rx1 - 64, c1_y + 35, battery["percent"], w=52, h=20)
        d.text((bx0 + 10, c1_y + 62), f"about {battery['percent']}% left", font=_font(12, mono=True, bold=False), fill=BLACK)
    else:
        d.text((bx0 + 10, c1_y + 36), "not reported", font=_font(16, mono=True), fill=BLACK)

    # Card 3: Radio / Hub
    d.rectangle([rx0, c2_y, rx0 + cw, c2_y + c2_h], outline=BLACK, width=2)
    d.text((rx0 + 10, c2_y + 8), "RADIO / HUB", font=_font(12), fill=RED)
    hub_line = f"{meta.hub_name or 'Hub'} · {meta.radio_spec or 'RF'}"
    d.text((rx0 + 10, c2_y + 26), _fits(hub_line, _font(15, mono=True), cw - 20), font=_font(15, mono=True), fill=BLACK)
    link_parts = []
    if rssi is not None:
        link_parts.append(f"RSSI {rssi} dBm")
    if poll_s is not None:
        link_parts.append(f"Poll {poll_s}s")
    link_str = " · ".join(link_parts) if link_parts else "PAN 0x535A"
    d.text((rx0 + 10, c2_y + 48), _fits(link_str, _font(12, mono=True, bold=False), cw - 20),
           font=_font(12, mono=True, bold=False), fill=BLACK)

    # Card 4: Board / Storage
    d.rectangle([bx0, c2_y, rx1, c2_y + c2_h], outline=BLACK, width=2)
    d.text((bx0 + 10, c2_y + 8), "BOARD / STORAGE", font=_font(12), fill=RED)
    d.text((bx0 + 10, c2_y + 26), _fits(meta.pcb_name or meta.moon, _font(15, mono=True), cw - 20),
           font=_font(15, mono=True), fill=BLACK)
    d.text((bx0 + 10, c2_y + 48), _fits(meta.storage_spec or meta.mcu_spec, _font(12, mono=True, bold=False), cw - 20),
           font=_font(12, mono=True, bold=False), fill=BLACK)

    # Notes box
    ny0 = c2_y + c2_h + 12
    ny1 = foot_y - 10
    d.rectangle([rx0, ny0, rx1, ny1], outline=BLACK, width=2)
    d.text((rx0 + 10, ny0 + 6), "NOTES", font=_font(12), fill=BLACK)
    note_clean = (note or "").strip() or f"{meta.planet} / {meta.moon} service label"
    nf = _font(15, bold=False)
    ny = ny0 + 26
    for line in _wrap(note_clean, nf, rw - 24, max(1, (ny1 - ny - 4) // 20)):
        d.text((rx0 + 10, ny), line, font=nf, fill=BLACK)
        ny += 20

    # Bottom footer: swatches + orientation mark + timestamp
    d.line([3, foot_y, w - 4, foot_y], fill=BLACK, width=2)
    swatches, legend = _palette_swatches(display)
    sx = 20
    sy = foot_y + 14
    for name, rgb in swatches:
        outline = BLACK if name in ("white", "yellow") else rgb
        d.rectangle([sx, sy, sx + 40, sy + 32], fill=rgb, outline=outline, width=2)
        sx += 46
    d.text((sx + 6, sy + 7), legend, font=_font(16, mono=True), fill=BLACK)

    d.polygon([(cx_mid, h - 12), (cx_mid + 10, h - 28), (cx_mid - 10, h - 28)], fill=BLACK)
    _right(d, sy + 8, when.strftime("%Y-%m-%d %H:%M"), _font(15, mono=True, bold=False), w - 20)
    return img


# ── Layout Class M: Medium Landscape (300..599 px wide, >= 200 px tall) ───────

def _draw_class_m(
    w: int, h: int, display: displays.DisplayPreset, meta: BoardMeta,
    node_id: int, alias: str | None, note: str | None, when: datetime,
    fw: dict | None, battery: dict | None, poll_s: int | None, rssi: int | None,
) -> Image.Image:
    has_y = "yellow" in display.colors
    img = Image.new("RGB", (w, h), WHITE)
    d = ImageDraw.Draw(img)
    d.fontmode = "1"
    d.rectangle([0, 0, w - 1, h - 1], outline=BLACK, width=2)

    # Header bar
    hdr_h = 34
    d.rectangle([2, 2, w - 3, 2 + hdr_h], fill=BLACK)
    d.rectangle([2, 2 + hdr_h, w - 3, 2 + hdr_h + 3], fill=YELLOW if has_y else RED)
    d.text((12, 8), "ShelfKit", font=_font(18), fill=YELLOW if has_y else WHITE)
    cx_mid = w // 2
    d.polygon([(cx_mid, 7), (cx_mid + 6, 15), (cx_mid - 6, 15)], fill=WHITE)
    _centre(d, cx_mid, 18, "TOP", _font(10), WHITE)

    pill_w = 46
    pill_x = w - 10 - pill_w
    d.rectangle([pill_x, 8, pill_x + pill_w, 29], fill=RED)
    _centre(d, pill_x + pill_w // 2, 12, f"0x{meta.board_id:02X}", _font(12, mono=True), WHITE)
    _right(d, 11, f"{meta.moon.upper()} · {meta.planet.upper()}", _font(13), pill_x - 8, fill=WHITE)

    body_top = 2 + hdr_h + 3
    foot_y = h - 36
    split_x = int(w * 0.42)
    d.line([split_x, body_top, split_x, foot_y], fill=BLACK, width=1)

    # Left column: Orbital emblem + Wireless ID + Alias
    lcx = split_x // 2
    draw_planet_moon_emblem(
        img, d, meta, lcx, body_top + 54, planet_r=21,
        detailed=True, has_yellow=has_y, moon_callout=False,
    )
    d.line([10, body_top + 114, split_x - 10, body_top + 114], fill=BLACK, width=1)
    _centre(d, lcx, body_top + 120, "WIRELESS ID", _font(10), BLACK)
    _centre(d, lcx, body_top + 134, f"{node_id:04X}", _font(42, mono=True), BLACK)

    if alias:
        ay = foot_y - 30
        d.rectangle([10, ay, split_x - 10, ay + 23], fill=YELLOW if has_y else RED, outline=BLACK if has_y else RED)
        af = _font(12)
        _centre(d, lcx, ay + 4, _fits(alias, af, split_x - 28), af, BLACK if has_y else WHITE)

    # Right column: spec + telemetry + notes
    rx0 = split_x + 12
    rx1 = w - 12
    rw = rx1 - rx0
    small = _font(11, bold=False)
    bold = _font(11)

    d.text((rx0, body_top + 8), _fits(meta.short_spec, _font(11, mono=True), rw), font=_font(11, mono=True), fill=RED)
    d.line([rx0, body_top + 25, rx1, body_top + 25], fill=BLACK, width=1)

    y = body_top + 34
    d.text((rx0, y), "FIRMWARE", font=small, fill=BLACK)
    _right(d, y, f"{fw['version']}-{fw['build']}" if fw else "not reported", bold, rx1)
    y += 22
    d.text((rx0, y), "BATTERY", font=small, fill=BLACK)
    if battery:
        start = _right(d, y, f"{battery['volts']:.2f} V", bold, rx1)
        _battery(d, start - 28, y + 1, battery["percent"])
    else:
        _right(d, y, "not reported", bold, rx1)
    y += 22
    d.text((rx0, y), "HUB / POLL", font=small, fill=BLACK)
    poll_txt = f"{meta.hub_name or 'Hub'} · {poll_s}s" if poll_s else (meta.hub_name or "Hub")
    _right(d, y, poll_txt, bold, rx1)
    y += 24

    # Notes box
    d.rectangle([rx0, y, rx1, foot_y - 8], outline=BLACK, width=1)
    d.text((rx0 + 6, y + 4), "NOTES", font=_font(10), fill=BLACK)
    note_clean = (note or "").strip() or f"{meta.planet} / {meta.moon}"
    ny = y + 20
    for line in _wrap(note_clean, small, rw - 14, max(1, (foot_y - 12 - ny) // 14)):
        d.text((rx0 + 6, ny), line, font=small, fill=BLACK)
        ny += 14

    # Footer
    d.line([2, foot_y, w - 3, foot_y], fill=BLACK, width=1)
    swatches, legend = _palette_swatches(display)
    sx = 10
    sy = foot_y + 9
    for name, rgb in swatches:
        d.rectangle([sx, sy, sx + 22, sy + 16], fill=rgb, outline=BLACK if name in ("white", "yellow") else rgb, width=1)
        sx += 26
    d.text((sx + 4, sy + 2), legend, font=_font(11, mono=True, bold=False), fill=BLACK)
    d.polygon([(cx_mid, h - 6), (cx_mid + 6, h - 14), (cx_mid - 6, h - 14)], fill=BLACK)
    _right(d, sy + 2, when.strftime("%Y-%m-%d %H:%M"), _font(11, mono=True, bold=False), w - 10)
    return img


# ── Layout Class S: Compact Portrait (width < 300, e.g. Europa 152x296) ──────

def _draw_class_s(
    w: int, h: int, display: displays.DisplayPreset, meta: BoardMeta,
    node_id: int, alias: str | None, note: str | None, when: datetime,
    fw: dict | None, battery: dict | None, poll_s: int | None, rssi: int | None,
) -> Image.Image:
    has_y = "yellow" in display.colors
    img = Image.new("RGB", (w, h), WHITE)
    d = ImageDraw.Draw(img)
    d.fontmode = "1"
    d.rectangle([0, 0, w - 1, h - 1], outline=BLACK, width=2)

    small = _font(11, bold=False)
    label = _font(11)
    inner = w - 2 * MARGIN - 4
    left, right = MARGIN + 2, w - MARGIN - 2
    cx = w // 2

    # Top orientation triangle
    d.polygon([(cx - 6, 14), (cx + 6, 14), (cx, 6)], fill=BLACK)

    # Compact red ShelfKit header with board ID on right
    d.rectangle([MARGIN, 18, w - 1 - MARGIN, 40], fill=RED)
    d.text((MARGIN + 5, 21), "ShelfKit", font=_font(14), fill=WHITE)
    _right(d, 23, f"0x{meta.board_id:02X}", _font(11, mono=True), w - MARGIN - 5, fill=WHITE)

    # Planet + Moon emblem strip (y = 44..94)
    draw_planet_moon_emblem(
        img, d, meta, MARGIN + 26, 69, planet_r=11,
        detailed=False, has_yellow=has_y,
    )
    tx = MARGIN + 56
    d.text((tx, 47), _fits(meta.moon.upper(), _font(14), w - MARGIN - tx - 2), font=_font(14), fill=BLACK)
    d.text((tx, 64), meta.planet.upper(), font=_font(10, mono=True), fill=RED)
    d.text((tx, 78), _fits(meta.short_spec, _font(10, mono=True, bold=False), w - MARGIN - tx - 2),
           font=_font(10, mono=True, bold=False), fill=BLACK)

    d.line([MARGIN, 95, w - 1 - MARGIN, 95], fill=BLACK, width=1)

    # Hero Wireless ID
    _centre(d, cx, 99, "WIRELESS ID", _font(10, bold=False), BLACK)
    _centre(d, cx, 111, f"{node_id:04X}", _font(36, mono=True), BLACK)

    y = 151
    if alias:
        af = _font(12)
        d.rectangle([MARGIN, y, w - 1 - MARGIN, y + 19], fill=BLACK)
        _centre(d, cx, y + 3, _fits(alias, af, inner), af, WHITE)
        y += 23

    note_clean = (note or "").strip()
    if note_clean and y < 176:
        room = max(1, (176 - y) // 12)
        for line in _wrap(note_clean, _font(10, bold=False), inner, min(2, room)):
            d.text((left, y), line, font=_font(10, bold=False), fill=BLACK)
            y += 12

    # Telemetry block
    y = max(y + 2, 178)
    d.line([MARGIN, y, w - 1 - MARGIN, y], fill=BLACK, width=1)
    y += 5
    d.text((left, y), "FIRMWARE", font=small, fill=BLACK)
    _right(d, y, f"{fw['version']}-{fw['build']}" if fw else "not reported", label, right)
    y += 16
    d.text((left, y), "BATTERY", font=small, fill=BLACK)
    if battery:
        start = _right(d, y, f"{battery['volts']:.2f} V", label, right)
        _battery(d, start - 26, y + 1, battery["percent"])
        y += 14
        sub = f"about {battery['percent']}% left"
        if poll_s:
            sub += f" · {poll_s}s"
        d.text((left, y), _fits(sub, small, inner), font=small, fill=BLACK)
    else:
        _right(d, y, "not reported", label, right)

    # Colour calibration swatches
    sy = h - 53
    d.line([MARGIN, sy - 5, w - 1 - MARGIN, sy - 5], fill=BLACK, width=1)
    swatches, legend = _palette_swatches(display)
    sw = 20 if len(swatches) <= 3 else 16
    sx = left
    for name, rgb in swatches:
        d.rectangle([sx, sy, sx + sw, sy + 15], fill=rgb,
                    outline=BLACK if name in ("white", "yellow") else rgb, width=1)
        sx += sw + 3
    d.text((sx + 2, sy + 2), legend, font=_font(10, mono=True, bold=False), fill=BLACK)

    # Timestamp + bottom orientation triangle
    _centre(d, cx, h - 32, when.strftime("%Y-%m-%d %H:%M"), _font(10, mono=True, bold=False), BLACK)
    d.polygon([(cx - 6, h - 14), (cx + 6, h - 14), (cx, h - 6)], fill=BLACK)
    return img


# ── Layout Class XS: Short Landscape (height < 200, e.g. 296x128 Saturn) ─────

def _draw_class_xs(
    w: int, h: int, display: displays.DisplayPreset, meta: BoardMeta,
    node_id: int, alias: str | None, note: str | None, when: datetime,
    fw: dict | None, battery: dict | None, poll_s: int | None, rssi: int | None,
) -> Image.Image:
    has_y = "yellow" in display.colors
    img = Image.new("RGB", (w, h), WHITE)
    d = ImageDraw.Draw(img)
    d.fontmode = "1"
    d.rectangle([0, 0, w - 1, h - 1], outline=BLACK, width=2)

    # Dark left sidebar with inverted Planet + Moon emblem
    side_w = 88
    d.rectangle([2, 2, side_w, h - 3], fill=BLACK)
    scx = (2 + side_w) // 2
    _centre(d, scx, 7, "ShelfKit", _font(11), YELLOW if has_y else WHITE)
    draw_planet_moon_emblem(
        img, d, meta, scx, 54, planet_r=12,
        detailed=False, inverted=True, has_yellow=has_y,
    )
    _centre(d, scx, h - 38, _fits(meta.moon.upper(), _font(12), side_w - 8), _font(12), WHITE)
    _centre(d, scx, h - 22, f"{meta.planet.upper()} · 0x{meta.board_id:02X}",
            _font(9, mono=True, bold=False), YELLOW if has_y else WHITE)

    # Right area: compact header + huge ID + alias + swatches/time
    rx0 = side_w + 8
    rx1 = w - 8
    rw = rx1 - rx0
    d.text((rx0, 7), "WIRELESS ID", font=_font(10), fill=RED)
    top_right = []
    if fw:
        top_right.append(f"{fw['version']}-{fw['build']}")
    if battery:
        top_right.append(f"{battery['volts']:.2f}V")
    if top_right:
        _right(d, 7, " · ".join(top_right), _font(10, mono=True, bold=False), rx1)

    d.text((rx0, 21), f"{node_id:04X}", font=_font(44, mono=True), fill=BLACK)

    ay = 72
    box_txt = (alias or note or f"{meta.planet} / {meta.moon}").strip()
    d.rectangle([rx0, ay, rx1, ay + 22], outline=BLACK, width=1)
    d.text((rx0 + 5, ay + 4), _fits(box_txt, _font(11), rw - 10), font=_font(11), fill=BLACK)

    # Bottom swatches + timestamp
    swatches, _legend = _palette_swatches(display)
    sx = rx0
    sy = h - 24
    for name, rgb in swatches:
        d.rectangle([sx, sy, sx + 16, sy + 14], fill=rgb,
                    outline=BLACK if name in ("white", "yellow") else rgb, width=1)
        sx += 19
    _right(d, sy + 2, when.strftime("%Y-%m-%d %H:%M"), _font(10, mono=True, bold=False), rx1)
    return img


# ── Public API ────────────────────────────────────────────────────────────────

def draw(
    node_id: int,
    alias: str | None = None,
    note: str | None = None,
    when: datetime | None = None,
    fw: dict | None = None,
    battery: dict | None = None,
    *,
    display: displays.DisplayPreset | str | None = None,
    board_id: int | None = None,
    poll_s: int | None = None,
    rssi: int | None = None,
) -> Image.Image:
    """Render the service label at the exact pixel dimensions and palette of `display`."""
    if isinstance(display, str):
        preset = displays.preset(display)
    elif display is not None:
        preset = display
    elif board_id is not None:
        preset = displays.preset_for_board(board_id)
    else:
        preset = displays.preset(None)

    meta = board_meta(board_id, preset)
    stamp = when or datetime.now()
    w, h = preset.width, preset.height

    if w >= 600 and w >= h:
        return _draw_class_l(w, h, preset, meta, node_id, alias, note, stamp, fw, battery, poll_s, rssi)
    if h < 200 and w > h:
        return _draw_class_xs(w, h, preset, meta, node_id, alias, note, stamp, fw, battery, poll_s, rssi)
    if w >= 300:
        return _draw_class_m(w, h, preset, meta, node_id, alias, note, stamp, fw, battery, poll_s, rssi)
    return _draw_class_s(w, h, preset, meta, node_id, alias, note, stamp, fw, battery, poll_s, rssi)


def write(
    path: Path,
    node_id: int,
    alias: str | None = None,
    note: str | None = None,
    when: datetime | None = None,
    fw: dict | None = None,
    battery: dict | None = None,
    *,
    display: displays.DisplayPreset | str | None = None,
    board_id: int | None = None,
    poll_s: int | None = None,
    rssi: int | None = None,
) -> Path:
    """Draw the label and save it; returns the path for the render pipeline."""
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    draw(
        node_id, alias, note, when, fw, battery,
        display=display, board_id=board_id, poll_s=poll_s, rssi=rssi,
    ).save(path, format="PNG")
    return path
