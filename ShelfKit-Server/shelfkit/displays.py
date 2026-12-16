"""Display presets: the panels a tag can carry.

A preset is what a drawing needs to know about a panel: its pixel size (in the
orientation the image pipeline works in) and the colours it can show. Apps draw
on a canvas built from the tag's preset, so supporting another shelf label means
adding a preset here, not touching any app that only reads `canvas.width` /
`canvas.height`.

Three panels are known: the Vusion 2.6" BWR on Europa (board 0x11, the default), the
G1 4.4" BWR on Io (0x12, size only: it cannot be sent images yet) and the Vusion 7.4"
BWRY on Ganymede (0x13). A preset's `encoding` says
how the push pipeline (png2epd, preview, hubhost) turns a frame into transport
planes:

  "bwr"   two 1-bit planes of 5624 bytes (black/white, red), ECO-compressible;
  "bwry"  one 2-bit frame in the panel's native 480x800 scan (00 black, 01 white,
          10 yellow, 11 red, MSB first): sent as one multi-colour ECO file (N=3,
          up to 16 KB) on plane 0 when it fits, or as two plain 48,000-byte halves
          on planes 0 and 1 otherwise - see eco.compress_bwry() & png2epd.to_bwry_planes().

`preset_for_board()` maps the board id a tag reports (shelfboard.h) to its preset.
"""

from __future__ import annotations

from dataclasses import dataclass, field

RGB = tuple[int, int, int]


@dataclass(frozen=True)
class DisplayPreset:
    id: str                      # stable key, stored per tag later on
    name: str                    # for people
    width: int                   # pixels, in the pipeline's (upright) orientation
    height: int
    colors: dict[str, RGB] = field(default_factory=dict)   # name -> RGB the panel can show
    encoding: str = "bwr"        # transport format, see the module docstring

    def as_dict(self) -> dict:
        return {"id": self.id, "name": self.name, "width": self.width, "height": self.height,
                "colors": {k: list(v) for k, v in self.colors.items()},
                "encoding": self.encoding}


_PRESETS: dict[str, DisplayPreset] = {}


def register(p: DisplayPreset) -> DisplayPreset:
    _PRESETS[p.id] = p
    return p


VUSION_26_BWR = register(DisplayPreset(
    id="vusion-2.6-bwr",
    name='SES-imagotag Vusion 2.6" BWR (GDEW026Z39)',
    width=152, height=296,
    colors={"black": (0, 0, 0), "white": (255, 255, 255), "red": (255, 0, 0)},
))

VUSION_74_BWRY = register(DisplayPreset(
    id="vusion-7.4-bwry",
    name='SES-imagotag Vusion 7.4" BWRY (E2741QS0B3)',
    width=800, height=480,
    colors={"black": (0, 0, 0), "white": (255, 255, 255), "yellow": (255, 255, 0),
            "red": (255, 0, 0)},
    encoding="bwry",
))

# Io's frames are not supported yet (Documentation/fleet/io.md: red plane first, 400 x 300):
# no encoder has this name, so a push is refused instead of sending it a Europa image.
G1_44_BWR = register(DisplayPreset(
    id="g1-4.4-bwr",
    name='SES-imagotag G1 4.4" BWR',
    width=400, height=300,
    colors={"black": (0, 0, 0), "white": (255, 255, 255), "red": (255, 0, 0)},
    encoding="bwr-red-first",
))

DEFAULT_PRESET = VUSION_26_BWR.id

# board id (shelfboard.h, firmware.BOARDS) -> the panel that board carries
BOARD_PRESETS: dict[int, str] = {
    0x11: VUSION_26_BWR.id,      # Europa
    0x12: G1_44_BWR.id,          # Io
    0x13: VUSION_74_BWRY.id,     # Ganymede
}


def preset(preset_id: str | None) -> DisplayPreset:
    """The preset with this id, or the default one for an unknown or missing id."""
    return _PRESETS.get(preset_id or "", _PRESETS[DEFAULT_PRESET])


def preset_for_board(board: int | None) -> DisplayPreset:
    """The panel of a tag that reported `board`; the default one for None (firmware
    from before board ids, which is always a Europa) or a board without a panel here."""
    return preset(BOARD_PRESETS.get(board) if board is not None else None)


def presets() -> list[dict]:
    return [p.as_dict() for p in _PRESETS.values()]
