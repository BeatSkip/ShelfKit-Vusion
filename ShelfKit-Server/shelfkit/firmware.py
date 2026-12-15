"""OTA firmware images: Intel HEX to binary, the CRC, and the DATA payloads.

One place for the wire format, shared by the server's Reflash action and by
tooling/ota-send.py, so the two cannot disagree about an opcode or the CRC. The
constants mirror `common/shelflink/inc/shelfmsg.h` and
`platform/ax8052/shared/shelfota/inc/shelfota.h`.
"""

from __future__ import annotations

import zlib
from pathlib import Path

# shelfmsg.h: firmware transfer opcodes and the payload layout
SM_OP_FW_BEGIN = 4
SM_OP_FW_CHUNK = 5
SM_OP_FW_END = 6
SM_FW_HDR = 3
SM_FW_CHUNK = 28          # SL_MAX_PAYLOAD - SM_FW_HDR
# 24-bit transfers (Ganymede / EFR32FG22, images over 64 KB): LE24 length and offset,
# IEEE CRC-32 instead of CRC-16. END is shared with the 16-bit transfer.
SM_OP_FW_BEGIN24 = 21     # [1..3] image length LE24, [4..7] CRC-32 LE32
SM_OP_FW_CHUNK24 = 22     # [1..3] offset LE24, [4..] data
SM_FW_HDR24 = 4
SM_FW_CHUNK24 = 27        # SL_MAX_PAYLOAD - SM_FW_HDR24

# shelfota.h: the image has to fit between 0x3000 and the bootloader's jump vector
IMAGE_MAX = 0xA7F0        # 0x3000..0xD7FE, minus the two vector bytes
AX8052_FLASH_END = 0x10000

# Ganymede (EFR32FG22, Cortex-M33): 16 KB bootloader at 0x0000, the application from
# 0x4000 to the end of the 256 KB flash. An app-only .hex starts at 0x4000; the factory
# "-full" .hex starts at 0x0000 and carries the bootloader too, so it is never sent OTA.
GANYMEDE_APP_BASE = 0x00004000
GANYMEDE_IMAGE_MAX = 0x3C000                  # 0x4000..0x3FFFF, 240 KB
ARM_FLASH_END = 0x00040000
ARM_SRAM_START = 0x20000000
ARM_SRAM_END = 0x20008000                     # 32 KB: the initial SP may equal the end
W25Q80_SECTOR = 4096
W25Q80_SECTOR_ERASE_S = 0.045                 # typical 4 KB sector erase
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


def crc32(data: bytes) -> int:
    """IEEE 802.3 CRC-32 (zlib's), as Ganymede checks a 24-bit transfer at FW_END."""
    return zlib.crc32(data) & 0xFFFFFFFF


def parse_hex(text: str) -> dict[int, int]:
    """Intel HEX -> {address: byte}, extended segment/linear addresses applied."""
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
    return cells


def _span(cells: dict[int, int], start: int, end: int) -> bytes:
    """cells[start..end] as bytes, the holes 0xFF."""
    return bytes(cells.get(addr, 0xFF) for addr in range(start, end + 1))


def hex_to_binary(text: str, max_addr: int = AX8052_FLASH_END, base_addr: int = 0) -> bytes:
    """Intel HEX -> one binary image from `base_addr` (address 0: an AX8052 image).

    Records arrive out of order and with gaps (the linker emits neither the
    padding between sections nor anything it did not write), so they are
    collected by address and the holes filled with 0xFF: the value erased flash
    reads as, and the value programming leaves untouched. Data below `base_addr`
    or at/above `max_addr` is refused.
    """
    cells = parse_hex(text)
    highest, lowest = max(cells), min(cells)
    if highest >= max_addr:
        size = "64 KB" if max_addr == AX8052_FLASH_END else f"{max_addr // 1024} KB"
        raise ImageError(f"address 0x{highest:04X} is outside the {size} flash")
    if lowest < base_addr:
        raise ImageError(f"address 0x{lowest:04X} is below the image base 0x{base_addr:04X}")
    return _span(cells, base_addr, highest)


def _le32(data: bytes, offset: int) -> int:
    return int.from_bytes(data[offset:offset + 4], "little")


def _looks_cortex_m(image: bytes) -> bool:
    """A Cortex-M vector table at offset 0: initial SP in SRAM, a Thumb reset address
    inside the 256 KB flash."""
    if len(image) < 8:
        return False
    sp, reset = _le32(image, 0), _le32(image, 4)
    return (ARM_SRAM_START <= sp <= ARM_SRAM_END and sp % 4 == 0
            and reset & 1 == 1 and reset < ARM_FLASH_END)


def _is_arm(image: bytes) -> bool:
    return board_info(image) == BOARD_GANYMEDE or _looks_cortex_m(image)


def load_image_at(path: Path) -> tuple[bytes, int]:
    """Read a .hex/.ihx or a raw .bin: (binary, flash address of its first byte).

    AX8052 images (64 KB flash) load from address 0, exactly as they always did.
    EFR32FG22 (Ganymede) images are recognised by their SKBD board id or the Cortex-M
    vector table at their lowest address: an app-only one loads from 0x4000, a factory
    one (bootloader + app) from 0x0000. A raw .bin is taken as an app at 0x4000 unless
    its reset vector points into the bootloader, which makes it a factory image.
    """
    path = Path(path)
    if not path.is_file():
        raise ImageError(f"{path} is not a file")
    try:
        if path.suffix.lower() in (".hex", ".ihx"):
            text = path.read_text(encoding="ascii", errors="replace")
        else:
            raw = path.read_bytes()
            if _is_arm(raw):
                full = len(raw) >= 8 and _le32(raw, 4) < GANYMEDE_APP_BASE
                return raw, 0 if full else GANYMEDE_APP_BASE
            return raw, 0
    except OSError as exc:
        raise ImageError(f"cannot read {path}: {exc}")
    cells = parse_hex(text)
    lowest, highest = min(cells), max(cells)
    if lowest < ARM_FLASH_END and _is_arm(_span(cells, lowest, min(highest, ARM_FLASH_END - 1))):
        if highest >= ARM_FLASH_END:
            raise ImageError(f"address 0x{highest:04X} is outside the 256 KB flash")
        base = GANYMEDE_APP_BASE if lowest >= GANYMEDE_APP_BASE else 0
        return _span(cells, base, highest), base
    if highest >= AX8052_FLASH_END:
        raise ImageError(f"address 0x{highest:04X} is outside the 64 KB flash")
    return _span(cells, 0, highest), 0


def load_image(path: Path) -> bytes:
    """Read a .hex/.ihx or a raw .bin and return the application binary (see
    load_image_at: from address 0 for AX8052, from the image's base for Ganymede)."""
    return load_image_at(path)[0]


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
    image, base = load_image_at(path)
    if _is_arm(image):
        return _check_arm(image, base)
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


def _check_arm(image: bytes, base: int) -> tuple[bytes, int]:
    """check_image() for a Ganymede (EFR32FG22) app: returns (image, reset address)."""
    if base < GANYMEDE_APP_BASE:
        raise ImageError(
            f"that image has data below 0x{GANYMEDE_APP_BASE:04X}: that is a full "
            "bootloader+app image; pick the app-only shelfkit-ganymede-*.hex for OTA")
    if len(image) < 8:
        raise ImageError("that image is too small to be an application")
    sp, reset = _le32(image, 0), _le32(image, 4)
    if not (ARM_SRAM_START <= sp <= ARM_SRAM_END and sp % 4 == 0):
        raise ImageError(
            f"initial stack pointer 0x{sp:08X} is not in SRAM "
            f"(0x{ARM_SRAM_START:08X}..0x{ARM_SRAM_END:08X}, 4-byte aligned)")
    if not (GANYMEDE_APP_BASE <= reset < ARM_FLASH_END) or not reset & 1:
        raise ImageError(
            f"reset vector 0x{reset:08X} is not a Thumb address in the app area "
            f"(0x{GANYMEDE_APP_BASE:05X}..0x{ARM_FLASH_END - 1:05X}, odd)")
    if len(image) > GANYMEDE_IMAGE_MAX:
        raise ImageError(
            f"image is {len(image)} bytes, the OTA window allows {GANYMEDE_IMAGE_MAX}")
    return image, reset


# ── board identity (common/shelflink/inc/shelfboard.h) ─────────────────────
# Every firmware image carries 'S' 'K' 'B' 'D', id, id ^ 0xFF; tags from 1.1.0-69 send the
# same id in poll byte 23 (the hub logs board=hh). Keep this table in step with shelfboard.h
# and Documentation/fleet/README.md.
BOARD_MAGIC = b"SKBD"
BOARD_EUROPA = 0x11
BOARD_GANYMEDE = 0x13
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


def is_24bit(image: bytes) -> bool:
    """Whether the image goes as a 24-bit transfer (BEGIN24/CHUNK24, CRC-32): every
    Ganymede image, and anything over 64 KB."""
    return board_info(image) == BOARD_GANYMEDE or len(image) > 0xFFFF


def erase_s(image: bytes) -> float:
    """How long a Ganymede tag spends erasing its W25Q80 for this image after BEGIN24
    (0 for a 16-bit transfer: Europa's erase is covered by FLASH_ERASE_SETTLE_S)."""
    if not is_24bit(image):
        return 0.0
    sectors = (len(image) + W25Q80_SECTOR - 1) // W25Q80_SECTOR
    return sectors * W25Q80_SECTOR_ERASE_S


def frames_24(image: bytes, chunk: int = SM_FW_CHUNK24):
    """The DATA payloads of a 24-bit transfer: BEGIN24, one CHUNK24 each, END.

    27-byte chunks keep every frame within SL_MAX_PAYLOAD = 31 (Juno, CC2531); up to
    SM_FW_CHUNK_BIG for a link that carries big frames."""
    if len(image) > 0xFFFFFF:
        raise ImageError(f"image is {len(image)} bytes, a 24-bit transfer carries at most 16 MB")
    chunk = max(1, min(chunk, SM_FW_CHUNK_BIG))
    crc = crc32(image)
    yield (bytes([SM_OP_FW_BEGIN24]) + len(image).to_bytes(3, "little")
           + crc.to_bytes(4, "little"))
    for offset in range(0, len(image), chunk):
        yield (bytes([SM_OP_FW_CHUNK24]) + offset.to_bytes(3, "little")
               + image[offset:offset + chunk])
    yield bytes([SM_OP_FW_END])


def frames(image: bytes, chunk: int = SM_FW_CHUNK):
    """The DATA payloads of one transfer: BEGIN, one CHUNK each, END.

    A Ganymede image (or one over 64 KB) goes as BEGIN24/CHUNK24/END instead; a
    small-frame chunk is cut to SM_FW_CHUNK24 there, so the 4-byte header still fits."""
    if is_24bit(image):
        yield from frames_24(image, min(chunk, SM_FW_CHUNK24) if chunk <= SM_FW_CHUNK else chunk)
        return
    chunk = max(1, min(chunk, SM_FW_CHUNK_BIG))
    crc = crc16(image)
    yield bytes([SM_OP_FW_BEGIN, len(image) & 0xFF, len(image) >> 8,
                 crc & 0xFF, crc >> 8])
    for offset in range(0, len(image), chunk):
        yield (bytes([SM_OP_FW_CHUNK, offset & 0xFF, offset >> 8])
               + image[offset:offset + chunk])
    yield bytes([SM_OP_FW_END])
