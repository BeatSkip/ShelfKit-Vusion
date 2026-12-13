#!/usr/bin/env python3
"""Render and validate the G1 4.4" service-screen display list (svc_layout.h).

Parses svc_layout.h and shared/g1epd/g1font.c directly (regex, no C compiler),
substitutes sample (or CLI-supplied) SVC_VAR_* values, renders in exact firmware
painter's order, checks bounds (including worst-case variable lengths) and
checks that no empty or out-of-range font glyphs are referenced.
"""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path

from PIL import Image

SVC_W = 400
SVC_H = 300

SVC_FILL = 1
SVC_TEXT = 2

SVC_WHITE = 0
SVC_BLACK = 1
SVC_RED = 2

SVC_LEFT = 0
SVC_CENTER = 1
SVC_RIGHT = 2

SVC_VAR_NONE = 0
SVC_VAR_NODE = 1
SVC_VAR_FW = 2
SVC_VAR_VDD = 3
SVC_VAR_NET = 4
SVC_VAR_CHAN = 5
SVC_VAR_STATE = 6
SVC_VAR_MAX_LEN = 14

CONSTANTS = {
    "SVC_W": SVC_W,
    "SVC_H": SVC_H,
    "SVC_FILL": SVC_FILL,
    "SVC_TEXT": SVC_TEXT,
    "SVC_WHITE": SVC_WHITE,
    "SVC_BLACK": SVC_BLACK,
    "SVC_RED": SVC_RED,
    "SVC_LEFT": SVC_LEFT,
    "SVC_CENTER": SVC_CENTER,
    "SVC_RIGHT": SVC_RIGHT,
    "SVC_VAR_NONE": SVC_VAR_NONE,
    "SVC_VAR_NODE": SVC_VAR_NODE,
    "SVC_VAR_FW": SVC_VAR_FW,
    "SVC_VAR_VDD": SVC_VAR_VDD,
    "SVC_VAR_NET": SVC_VAR_NET,
    "SVC_VAR_CHAN": SVC_VAR_CHAN,
    "SVC_VAR_STATE": SVC_VAR_STATE,
    "SVC_VAR_MAX_LEN": SVC_VAR_MAX_LEN,
}

VAR_NAMES = {
    SVC_VAR_NONE: "SVC_VAR_NONE",
    SVC_VAR_NODE: "SVC_VAR_NODE",
    SVC_VAR_FW: "SVC_VAR_FW",
    SVC_VAR_VDD: "SVC_VAR_VDD",
    SVC_VAR_NET: "SVC_VAR_NET",
    SVC_VAR_CHAN: "SVC_VAR_CHAN",
    SVC_VAR_STATE: "SVC_VAR_STATE",
}

DEFAULT_VARS = {
    SVC_VAR_NODE: "8A3F",
    SVC_VAR_FW: "1.1.0-56",
    SVC_VAR_VDD: "2.97V",
    SVC_VAR_NET: "5A",
    SVC_VAR_CHAN: "CH125 2425MHZ",
    SVC_VAR_STATE: "NOT PAIRED",
}

# Maximum character count each dynamic variable can take at boot.
# NODE is always 4 hex digits and NET is 2 hex digits per svc.h; variable-length
# fields are checked up to SVC_VAR_MAX_LEN (14).
VAR_MAX_LENS = {
    SVC_VAR_NODE: 4,
    SVC_VAR_FW: SVC_VAR_MAX_LEN,
    SVC_VAR_VDD: SVC_VAR_MAX_LEN,
    SVC_VAR_NET: SVC_VAR_MAX_LEN,
    SVC_VAR_CHAN: SVC_VAR_MAX_LEN,
    SVC_VAR_STATE: SVC_VAR_MAX_LEN,
}

PALETTE = {
    SVC_WHITE: (255, 255, 255),
    SVC_BLACK: (0, 0, 0),
    SVC_RED: (255, 0, 0),
}

G1_FONT_FIRST = 0x20
G1_FONT_LAST = 0x5F


@dataclass
class SvcItem:
    index: int
    op: int
    colour: int
    x: int
    y: int
    w: int
    h: int
    var: int
    text: str | None


def strip_c_comments(src: str) -> str:
    """Remove /* ... */ and // ... comments while preserving string literals."""
    pattern = re.compile(
        r'"(?:\\.|[^"\\])*"|/\*.*?\*/|//[^\n]*',
        re.DOTALL,
    )

    def _replace(match: re.Match[str]) -> str:
        tok = match.group(0)
        return tok if tok.startswith('"') else " "

    return pattern.sub(_replace, src)


def parse_g1font(path: Path) -> list[list[int]]:
    """Parse g1_font[64][5] from g1font.c."""
    src = strip_c_comments(path.read_text(encoding="utf-8"))
    m = re.search(
        r"g1_font\s*\[\s*64\s*\]\s*\[\s*5\s*\]\s*=\s*\{(.*?)\}\s*;",
        src,
        re.DOTALL,
    )
    if not m:
        raise ValueError(f"Could not locate g1_font[64][5] in {path}")
    body = m.group(1)
    glyphs: list[list[int]] = []
    for entry in re.findall(r"\{([^}]*)\}", body):
        vals = [int(tok.strip(), 0) for tok in entry.split(",") if tok.strip()]
        if len(vals) > 5:
            raise ValueError(f"Glyph {len(glyphs)} has {len(vals)} columns (>5)")
        vals.extend([0] * (5 - len(vals)))
        glyphs.append(vals)
    if len(glyphs) != 64:
        raise ValueError(f"Expected 64 glyphs in {path}, found {len(glyphs)}")
    return glyphs


def _eval_int(expr: str) -> int:
    expr = expr.strip()
    if expr in CONSTANTS:
        return CONSTANTS[expr]
    # Support simple integer expressions using constants and +/-/*
    def _sub(match: re.Match[str]) -> str:
        name = match.group(0)
        if name not in CONSTANTS:
            raise ValueError(f"Unknown identifier {name!r} in expression {expr!r}")
        return str(CONSTANTS[name])

    replaced = re.sub(r"\b[A-Za-z_][A-Za-z0-9_]*\b", _sub, expr)
    if not re.fullmatch(r"[0-9xXa-fA-F+\-*/()\s]+", replaced):
        raise ValueError(f"Unsupported integer expression: {expr!r}")
    return int(eval(replaced, {"__builtins__": {}}, {}))


def _parse_text_field(tok: str) -> str | None:
    tok = tok.strip()
    if tok in ("0", "NULL", "(void*)0", "(const char *)0"):
        return None
    # Handle adjacent C string literals if any
    parts = re.findall(r'"((?:\\.|[^"\\])*)"', tok)
    if not parts or "".join(f'"{p}"' for p in parts).replace(" ", "") != re.sub(
        r'"\s+"', '""', tok
    ).replace(" ", ""):
        # Verify nothing outside quotes remains
        stripped = re.sub(r'"(?:\\.|[^"\\])*"', "", tok).strip()
        if stripped:
            raise ValueError(f"Invalid text field: {tok!r}")
    joined = "".join(parts)
    return bytes(joined, "utf-8").decode("unicode_escape")


def _split_fields(entry: str) -> list[str]:
    fields: list[str] = []
    buf: list[str] = []
    in_str = False
    esc = False
    for ch in entry:
        if in_str:
            buf.append(ch)
            if esc:
                esc = False
            elif ch == "\\":
                esc = True
            elif ch == '"':
                in_str = False
        else:
            if ch == '"':
                in_str = True
                buf.append(ch)
            elif ch == ",":
                fields.append("".join(buf).strip())
                buf = []
            else:
                buf.append(ch)
    tail = "".join(buf).strip()
    if tail:
        fields.append(tail)
    return fields


def parse_layout(path: Path) -> list[SvcItem]:
    """Parse svc_layout[] from svc_layout.h."""
    src = strip_c_comments(path.read_text(encoding="utf-8"))
    m = re.search(
        r"svc_layout\s*\[\s*\]\s*=\s*\{(.*?)\}\s*;",
        src,
        re.DOTALL,
    )
    if not m:
        raise ValueError(f"Could not locate svc_layout[] in {path}")
    body = m.group(1)

    # Extract top-level { ... } initialisers while respecting quoted strings
    entries: list[str] = []
    depth = 0
    in_str = False
    esc = False
    start = -1
    for i, ch in enumerate(body):
        if in_str:
            if esc:
                esc = False
            elif ch == "\\":
                esc = True
            elif ch == '"':
                in_str = False
            continue
        if ch == '"':
            in_str = True
        elif ch == "{":
            if depth == 0:
                start = i + 1
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0 and start >= 0:
                entries.append(body[start:i])
                start = -1

    items: list[SvcItem] = []
    field_order = ("op", "colour", "x", "y", "w", "h", "var", "text")
    for idx, raw in enumerate(entries):
        raw_fields = _split_fields(raw)
        if not raw_fields:
            continue
        if any(f.startswith(".") for f in raw_fields):
            # Designated initialiser support
            values: dict[str, str] = {k: "0" for k in field_order}
            for f in raw_fields:
                dm = re.match(r"\.\s*([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.+)", f, re.DOTALL)
                if not dm or dm.group(1) not in values:
                    raise ValueError(f"Item {idx}: invalid designated field {f!r}")
                values[dm.group(1)] = dm.group(2).strip()
            ordered = [values[k] for k in field_order]
        else:
            if len(raw_fields) != 8:
                raise ValueError(
                    f"Item {idx}: expected 8 fields, got {len(raw_fields)}: {raw!r}"
                )
            ordered = raw_fields

        items.append(
            SvcItem(
                index=idx,
                op=_eval_int(ordered[0]),
                colour=_eval_int(ordered[1]),
                x=_eval_int(ordered[2]),
                y=_eval_int(ordered[3]),
                w=_eval_int(ordered[4]),
                h=_eval_int(ordered[5]),
                var=_eval_int(ordered[6]),
                text=_parse_text_field(ordered[7]),
            )
        )
    return items


def text_bbox(x: int, y: int, scale: int, align: int, length: int) -> tuple[int, int, int, int]:
    """Return (x0, y0, x1, y1) half-open pixel bounds for text of given length."""
    if length <= 0:
        return (x, y, x, y)
    tw = length * 6 * scale - scale
    th = 7 * scale
    if align == SVC_LEFT:
        x0 = x
    elif align == SVC_CENTER:
        x0 = x - tw // 2
    elif align == SVC_RIGHT:
        x0 = x - tw
    else:
        raise ValueError(f"Invalid alignment {align}")
    return (x0, y, x0 + tw, y + th)


def validate_and_render(
    items: list[SvcItem],
    font: list[list[int]],
    variables: dict[int, str],
) -> tuple[Image.Image, list[str], list[str]]:
    """Validate layout and render to a 400x300 RGB image.

    Returns (image, errors, warnings).
    """
    img = Image.new("RGB", (SVC_W, SVC_H), PALETTE[SVC_WHITE])
    px = img.load()
    errors: list[str] = []
    warnings: list[str] = []

    if len(items) > 40:
        warnings.append(f"Item count is {len(items)} (target <= ~40)")

    for item in items:
        if item.colour not in PALETTE:
            errors.append(f"Item {item.index}: invalid colour {item.colour}")
            continue
        rgb = PALETTE[item.colour]

        if item.op == SVC_FILL:
            x0, y0, x1, y1 = item.x, item.y, item.x + item.w, item.y + item.h
            if item.w <= 0 or item.h <= 0:
                errors.append(
                    f"Item {item.index}: SVC_FILL non-positive size ({item.w}x{item.h})"
                )
            if x0 < 0 or y0 < 0 or x1 > SVC_W or y1 > SVC_H:
                errors.append(
                    f"Item {item.index}: SVC_FILL ({x0},{y0})..({x1 - 1},{y1 - 1}) "
                    f"out of bounds 0..{SVC_W - 1} x 0..{SVC_H - 1}"
                )
            for py in range(max(0, y0), min(SVC_H, y1)):
                for px_i in range(max(0, x0), min(SVC_W, x1)):
                    px[px_i, py] = rgb

        elif item.op == SVC_TEXT:
            scale = item.w
            align = item.h
            if not (1 <= scale <= 8):
                errors.append(f"Item {item.index}: invalid text scale {scale} (must be 1..8)")
                continue
            if scale < 2:
                warnings.append(f"Item {item.index}: scale 1 text is too small for a shelf tag")
            if align not in (SVC_LEFT, SVC_CENTER, SVC_RIGHT):
                errors.append(f"Item {item.index}: invalid align {align}")
                continue
            if item.var == SVC_VAR_NONE:
                if item.text is None:
                    errors.append(f"Item {item.index}: SVC_VAR_NONE with NULL text")
                    continue
                s = item.text
                label = repr(s)
            else:
                if item.var not in variables:
                    errors.append(f"Item {item.index}: unknown var {item.var}")
                    continue
                s = variables[item.var]
                label = f"{VAR_NAMES.get(item.var, item.var)}={s!r}"

            # Check actual rendered bounds
            x0, y0, x1, y1 = text_bbox(item.x, item.y, scale, align, len(s))
            if x0 < 0 or y0 < 0 or x1 > SVC_W or y1 > SVC_H:
                errors.append(
                    f"Item {item.index}: SVC_TEXT {label} bounds "
                    f"({x0},{y0})..({x1 - 1},{y1 - 1}) out of 0..{SVC_W - 1} x 0..{SVC_H - 1}"
                )

            # Check worst-case bounds for dynamic variables
            if item.var != SVC_VAR_NONE:
                max_len = VAR_MAX_LENS.get(item.var, SVC_VAR_MAX_LEN)
                mx0, my0, mx1, my1 = text_bbox(item.x, item.y, scale, align, max_len)
                if mx0 < 0 or my0 < 0 or mx1 > SVC_W or my1 > SVC_H:
                    errors.append(
                        f"Item {item.index}: SVC_TEXT {VAR_NAMES[item.var]} at max length "
                        f"({max_len} chars) bounds ({mx0},{my0})..({mx1 - 1},{my1 - 1}) "
                        f"out of 0..{SVC_W - 1} x 0..{SVC_H - 1}"
                    )

            # Draw glyphs and check for empty/out-of-range glyphs
            for ci, ch in enumerate(s):
                code = ord(ch)
                if not (G1_FONT_FIRST <= code <= G1_FONT_LAST):
                    errors.append(
                        f"Item {item.index}: char {ch!r} (0x{code:02X}) in {label} "
                        f"outside font range 0x20..0x5F"
                    )
                    continue
                cols = font[code - G1_FONT_FIRST]
                if ch != " " and not any(cols):
                    errors.append(
                        f"Item {item.index}: char {ch!r} (0x{code:02X}) in {label} "
                        f"has an empty glyph in g1font.c"
                    )
                    continue
                cx = x0 + ci * 6 * scale
                for col_idx, col_bits in enumerate(cols):
                    for row_idx in range(7):
                        if (col_bits >> row_idx) & 1:
                            bx = cx + col_idx * scale
                            by = y0 + row_idx * scale
                            for dy in range(scale):
                                py = by + dy
                                if 0 <= py < SVC_H:
                                    for dx in range(scale):
                                        px_i = bx + dx
                                        if 0 <= px_i < SVC_W:
                                            px[px_i, py] = rgb
        else:
            errors.append(f"Item {item.index}: unknown op {item.op}")

    return img, errors, warnings


def main(argv: list[str] | None = None) -> int:
    here = Path(__file__).resolve().parent
    default_layout = here.parent / "src" / "svc_layout.h"
    default_font = here.parent.parent / "shared" / "g1epd" / "g1font.c"
    default_out = here / "svc_preview.png"

    parser = argparse.ArgumentParser(
        description="Render the G1 4.4\" service screen display list to PNG."
    )
    parser.add_argument("--layout", type=Path, default=default_layout, help="Path to svc_layout.h")
    parser.add_argument("--font", type=Path, default=default_font, help="Path to g1font.c")
    parser.add_argument("-o", "--out", type=Path, default=default_out, help="Output 1x PNG path")
    parser.add_argument("--node", default=DEFAULT_VARS[SVC_VAR_NODE], help="SVC_VAR_NODE value")
    parser.add_argument("--fw", default=DEFAULT_VARS[SVC_VAR_FW], help="SVC_VAR_FW value")
    parser.add_argument("--vdd", default=DEFAULT_VARS[SVC_VAR_VDD], help="SVC_VAR_VDD value")
    parser.add_argument("--net", default=DEFAULT_VARS[SVC_VAR_NET], help="SVC_VAR_NET value")
    parser.add_argument("--chan", default=DEFAULT_VARS[SVC_VAR_CHAN], help="SVC_VAR_CHAN value")
    parser.add_argument("--state", default=DEFAULT_VARS[SVC_VAR_STATE], help="SVC_VAR_STATE value")
    parser.add_argument(
        "--max-vars",
        action="store_true",
        help="Substitute worst-case max-length strings for all variables",
    )
    args = parser.parse_args(argv)

    font = parse_g1font(args.font)
    items = parse_layout(args.layout)

    if args.max_vars:
        variables = {
            SVC_VAR_NODE: "8A3F",
            SVC_VAR_FW: "12.34.56-12345",
            SVC_VAR_VDD: "3.30V  100 PCT",
            SVC_VAR_NET: "5A-MAXLEN-0123",
            SVC_VAR_CHAN: "CH125 2425MHZ!",
            SVC_VAR_STATE: "NOT PAIRED NOW",
        }
    else:
        variables = {
            SVC_VAR_NODE: args.node,
            SVC_VAR_FW: args.fw,
            SVC_VAR_VDD: args.vdd,
            SVC_VAR_NET: args.net,
            SVC_VAR_CHAN: args.chan,
            SVC_VAR_STATE: args.state,
        }

    img, errors, warnings = validate_and_render(items, font, variables)

    out_1x: Path = args.out
    out_2x = out_1x.with_stem(out_1x.stem + "_2x")
    out_1x.parent.mkdir(parents=True, exist_ok=True)
    img.save(out_1x, format="PNG")
    img.resize((SVC_W * 2, SVC_H * 2), Image.Resampling.NEAREST).save(out_2x, format="PNG")

    print(f"Items: {len(items)}")
    print(f"Wrote 1x: {out_1x}")
    print(f"Wrote 2x: {out_2x}")
    for w in warnings:
        print(f"WARNING: {w}", file=sys.stderr)
    for e in errors:
        print(f"ERROR: {e}", file=sys.stderr)

    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main())
