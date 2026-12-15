"""OTA firmware images: Intel HEX to binary, the CRC, and the DATA payloads.

One place for the wire format, shared by the server's Reflash action and by
tooling/ota-send.py, so the two cannot disagree about an opcode or the CRC. The
constants mirror `common/shelflink/inc/shelfmsg.h` and
`platform/ax8052/shared/shelfota/inc/shelfota.h`.
"""

from __future__ import annotations

from pathlib import Path

# shelfmsg.h: firmware transfer opcodes and the payload layout
SM_OP_FW_BEGIN = 4
SM_OP_FW_CHUNK = 5
SM_OP_FW_END = 6
SM_FW_HDR = 3
SM_FW_CHUNK = 28          # SL_MAX_PAYLOAD - SM_FW_HDR

# shelfota.h: the image has to fit between 0x3000 and the bootloader's jump vector
IMAGE_MAX = 0xA7F0        # 0x3000..0xD7FE, minus the two vector bytes
BYTES = "bytes"           # only used in messages


class ImageError(ValueError):
    """The file is not something the tag can accept."""


def crc16(data: bytes, crc: int = 0xFFFF) -> int:
    """CRC-16/CCITT, poly 0x1021, MSB first - shelfota.c ota_crc16()."""
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def hex_to_binary(text: str) -> bytes:
    """Intel HEX -> one binary image from address 0.

    Records arrive out of order and with gaps (the linker emits neither the
    padding between sections nor anything it did not write), so they are
    collected by address and the holes filled with 0xFF: the value erased flash
    reads as, and the value programming leaves untouched.
    """
    cells: dict[int, int] = {}
    base = 0
    for number, line in enumerate(text.splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        if not line.startswith(":"):
            raise ImageError(f"line {number}: not an Intel HEX record")
        try:
            raw = bytes.fromhex(line[1:])
        except ValueError:
            raise ImageError(f"line {number}: not hex")
        if (sum(raw) & 0xFF) != 0:
            raise ImageError(f"line {number}: bad checksum")
        count, addr, rtype = raw[0], (raw[1] << 8) | raw[2], raw[3]
        payload = raw[4:4 + count]
        if rtype == 0x00:
            for i, byte in enumerate(payload):
                cells[base + addr + i] = byte
        elif rtype == 0x01:
            break
        elif rtype == 0x02:
            base = ((payload[0] << 8) | payload[1]) << 4
        elif rtype == 0x04:
            base = ((payload[0] << 8) | payload[1]) << 16
        elif rtype not in (0x03, 0x05):
            raise ImageError(f"line {number}: unsupported record type {rtype}")
    if not cells:
        raise ImageError("that .hex file has no data records")
    highest = max(cells)
    if highest >= 0x10000:
        raise ImageError(f"address 0x{highest:04X} is outside the 64 KB flash")
    return bytes(cells.get(addr, 0xFF) for addr in range(highest + 1))


def load_image(path: Path) -> bytes:
    """Read a .hex/.ihx or a raw .bin and return the application binary."""
    path = Path(path)
    if not path.is_file():
        raise ImageError(f"{path} is not a file")
    try:
        if path.suffix.lower() in (".hex", ".ihx"):
            return hex_to_binary(path.read_text(encoding="ascii", errors="replace"))
        return path.read_bytes()
    except OSError as exc:
        raise ImageError(f"cannot read {path}: {exc}")


FW_MAGIC = b"SKFW"
FW_INFO_LEN = 10


def build_info(image: bytes) -> dict | None:
    """The version stamped into a firmware image, or None for one built without it.

    shelfver.h stores 'S' 'K' 'F' 'W', major, minor, patch, build (LE16) and a check byte
    that makes the ten bytes sum to 0 mod 256, as a constant in
    the code. It is found by its magic, so it does not matter where the linker put it.
    """
    start = image.find(FW_MAGIC)
    while start != -1:
        block = image[start:start + FW_INFO_LEN]
        if len(block) == FW_INFO_LEN and sum(block) & 0xFF == 0:
            major, minor, patch = block[4], block[5], block[6]
            build = block[7] | (block[8] << 8)
            version = f"{major}.{minor}.{patch}"
            return {"version": version, "build": build, "text": f"{version}-{build}"}
        start = image.find(FW_MAGIC, start + 1)
    return None


_info_cache: dict[str, tuple[float, dict | None]] = {}


def file_info(path: Path) -> dict | None:
    """build_info() of a .hex/.bin on disk, cached until the file changes."""
    path = Path(path)
    try:
        mtime = path.stat().st_mtime
    except OSError:
        return None
    hit = _info_cache.get(str(path))
    if hit and hit[0] == mtime:
        return hit[1]
    try:
        info = build_info(load_image(path))
    except ImageError:
        info = None
    _info_cache[str(path)] = (mtime, info)
    return info


def check_image(path: Path) -> tuple[bytes, int]:
    """Load an image and check it is one the bootloader can install.

    Returns (image, entry address). Raises ImageError with a reason the UI can
    show, before anything is sent.
    """
    image = load_image(path)
    if len(image) < 4:
        raise ImageError("that image is too small to be an application")
    if image[0] != 0x02:
        raise ImageError(
            f"image starts with 0x{image[0]:02X}, not a reset jump (0x02); "
            "the bootloader needs 02 hi lo at offset 0")
    if len(image) > IMAGE_MAX:
        raise ImageError(
            f"image is {len(image)} bytes, the OTA window allows {IMAGE_MAX}")
    return image, (image[1] << 8) | image[2]


# ── board identity (common/shelflink/inc/shelfboard.h) ─────────────────────
# Every firmware image carries 'S' 'K' 'B' 'D', id, id ^ 0xFF; tags from 1.1.0-69 send the
# same id in poll byte 23 (the hub logs board=hh). Keep this table in step with shelfboard.h
# and Documentation/fleet/README.md.
BOARD_MAGIC = b"SKBD"
BOARD_EUROPA = 0x11
BOARDS = {
    0x11: "Europa", 0x12: "Io", 0x13: "Ganymede", 0x14: "Callisto",
    0x20: "Saturn", 0x21: "Saturn-1.54", 0x22: "Saturn-2.9", 0x23: "Saturn-4.2",
    0x24: "Saturn-7.4", 0x25: "Saturn-2.2", 0x26: "Saturn-1.6",
    0xA1: "Galileo", 0xA2: "Juno", 0xA3: "Voyager", 0xA4: "Pioneer", 0xA5: "Mariner",
    0xE1: "Hubble",
}


def board_name(board: int | None) -> str | None:
    if board is None:
        return None
    return BOARDS.get(board, f"board 0x{board:02X}")


def board_info(image: bytes) -> int | None:
    """The board id stamped into an image, or None for one built before board ids."""
    start = image.find(BOARD_MAGIC)
    while start != -1:
        block = image[start:start + 6]
        if len(block) == 6 and block[4] ^ block[5] == 0xFF:
            return block[4]
        start = image.find(BOARD_MAGIC, start + 1)
    return None


def file_board(path: Path) -> int | None:
    """board_info() of a .hex/.bin on disk (None if it has no marker or does not load)."""
    path = Path(path)
    try:
        return board_info(load_image(path))
    except ImageError:
        pass
    # not a 64 KB AX8052 image (an RP2350 one sits at 0x10000000): scan the data records
    try:
        data = bytearray()
        for line in path.read_text(encoding="ascii", errors="replace").splitlines():
            if line.startswith(":") and len(line) >= 11 and line[7:9] == "00":
                data += bytes.fromhex(line[9:9 + 2 * int(line[1:3], 16)])
        return board_info(bytes(data))
    except (OSError, ValueError):
        return None


def check_board(image: bytes, tag_board: int | None) -> str | None:
    """Why this image must not go to a tag that reported tag_board, or None if it may.

    A tag that never reported a board runs firmware from before 1.1.0-69; every tag that
    takes wireless updates at that age is a Europa (AX8052) one.
    """
    have = board_info(image)
    if have is None:
        return ("the image has no board id (built before 1.1.0-69): the tag would refuse it; "
                "rebuild it or flash over serial")
    want = BOARD_EUROPA if tag_board is None else tag_board
    if have != want:
        return (f"the image is for {board_name(have)} (0x{have:02X}), the tag is "
                f"{board_name(want)} (0x{want:02X})"
                + ("" if tag_board is not None else ", assumed: it has not reported a board yet"))
    return None


SM_FW_CHUNK_BIG = 128    # tags from 1.1.0-63 (SL_MAX_PAYLOAD 136)


def frames(image: bytes, chunk: int = SM_FW_CHUNK):
    """The DATA payloads of one transfer: BEGIN, one CHUNK each, END."""
    chunk = max(1, min(chunk, SM_FW_CHUNK_BIG))
    crc = crc16(image)
    yield bytes([SM_OP_FW_BEGIN, len(image) & 0xFF, len(image) >> 8,
                 crc & 0xFF, crc >> 8])
    for offset in range(0, len(image), chunk):
        yield (bytes([SM_OP_FW_CHUNK, offset & 0xFF, offset >> 8])
               + image[offset:offset + chunk])
    yield bytes([SM_OP_FW_END])
