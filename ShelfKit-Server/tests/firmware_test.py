"""Wireless firmware images (shelfkit/firmware.py): Europa's 16-bit transfer exactly as
before, Ganymede's 24-bit one (BEGIN24 / CHUNK24 / END, CRC-32, app at 0x4000), the
factory-image refusal, and the 1 MB W25Q80 read-back range.

    python tests/firmware_test.py

Same style as smoke.py: no pytest, exit code 0 = everything passed.
"""
from __future__ import annotations

import random
import sys
import tempfile
import zlib
from pathlib import Path

SERVER = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SERVER))

from shelfkit import firmware, flashdump  # noqa: E402

FAILED: list[str] = []
SL_MAX_PAYLOAD = 31          # what every firmware frame fits in (shelflink.h SL_MAX_PAYLOAD is 32)


def check(name: str, ok: bool, detail=None) -> None:
    if ok:
        print(f"  PASS {name}")
    else:
        FAILED.append(name)
        print(f"  FAIL {name}" + (f"  <<< {detail}" if detail is not None else ""))


def raises(fn, *args) -> str | None:
    """The ImageError message, or None if it did not raise."""
    try:
        fn(*args)
    except firmware.ImageError as exc:
        return str(exc)
    return None


# ── building test images ──────────────────────────────────────────────────

def to_hex(blobs: dict[int, bytes]) -> str:
    """{address: bytes} -> Intel HEX, 16-byte records, type 04 where the top half moves."""
    lines, upper = [], None

    def record(addr16: int, rtype: int, data: bytes) -> str:
        raw = bytes([len(data), addr16 >> 8, addr16 & 0xFF, rtype]) + data
        return ":" + (raw + bytes([(-sum(raw)) & 0xFF])).hex().upper()

    for base, blob in sorted(blobs.items()):
        for off in range(0, len(blob), 16):
            addr = base + off
            if addr >> 16 != upper:
                upper = addr >> 16
                lines.append(record(0, 0x04, upper.to_bytes(2, "big")))
            lines.append(record(addr & 0xFFFF, 0x00, blob[off:off + 16]))
    lines.append(":00000001FF")
    return "\n".join(lines) + "\n"


def stamps(board: int, build: int = 42) -> bytes:
    """SKFW 1.2.3-<build> (sums to 0) + SKBD <board> <board ^ 0xFF>."""
    fw = bytearray(b"SKFW" + bytes([1, 2, 3, build & 0xFF, build >> 8]))
    fw.append((-sum(fw)) & 0xFF)
    return bytes(fw) + b"SKBD" + bytes([board, board ^ 0xFF])


def europa_image(size: int = 30000) -> bytes:
    rng = random.Random(1)
    body = bytearray(rng.randrange(256) for _ in range(size))
    body[0:3] = b"\x02\x02\x1b"                 # LJMP 0x021B
    mark = stamps(firmware.BOARD_EUROPA, 68)
    body[1000:1000 + len(mark)] = mark
    return bytes(body)


def arm_vectors(sp: int, reset: int) -> bytes:
    return sp.to_bytes(4, "little") + reset.to_bytes(4, "little")


def ganymede_app(size: int = 100_000, sp: int = 0x20008000, reset: int = 0x00004101,
                 board: int | None = firmware.BOARD_GANYMEDE) -> bytes:
    rng = random.Random(2)
    body = bytearray(rng.randrange(256) for _ in range(size))
    body[0:8] = arm_vectors(sp, reset)
    # no stray marker in the random filler
    while body.find(b"SKBD") != -1 or body.find(b"SKFW") != -1:
        body[body.find(b"SK"):body.find(b"SK") + 2] = b"\0\0"
    if board is not None:
        mark = stamps(board, 77)
        body[0x200:0x200 + len(mark)] = mark
    return bytes(body)


def ganymede_bootloader() -> bytes:
    blob = bytearray(b"\xa5" * 0x3000)
    blob[0:8] = arm_vectors(0x20008000, 0x00000101)
    return bytes(blob)


def write(tmp: Path, name: str, data) -> Path:
    path = tmp / name
    (path.write_text if isinstance(data, str) else path.write_bytes)(data)
    return path


# ── the old 16-bit transfer, as it was before 24-bit support ──────────────

def legacy_frames(image: bytes, chunk: int = 28):
    chunk = max(1, min(chunk, 128))
    crc = firmware.crc16(image)
    yield bytes([4, len(image) & 0xFF, len(image) >> 8, crc & 0xFF, crc >> 8])
    for offset in range(0, len(image), chunk):
        yield bytes([5, offset & 0xFF, offset >> 8]) + image[offset:offset + chunk]
    yield bytes([6])


def reassemble24(payloads: list[bytes]) -> bytes:
    begin = payloads[0]
    length = int.from_bytes(begin[1:4], "little")
    out = bytearray(b"\xff" * length)
    for p in payloads[1:-1]:
        off = int.from_bytes(p[1:4], "little")
        out[off:off + len(p) - 4] = p[4:]
    return bytes(out)


# ── tests ─────────────────────────────────────────────────────────────────

def test_constants() -> None:
    print("wire constants (shelfmsg.h)")
    check("BEGIN24 = 21, CHUNK24 = 22, END = 6",
          (firmware.SM_OP_FW_BEGIN24, firmware.SM_OP_FW_CHUNK24, firmware.SM_OP_FW_END)
          == (21, 22, 6))
    check("CHUNK24 header 4 + 27 data = 31 bytes",
          firmware.SM_FW_HDR24 + firmware.SM_FW_CHUNK24 == SL_MAX_PAYLOAD)
    check("16-bit header 3 + 28 data = 31 bytes",
          firmware.SM_FW_HDR + firmware.SM_FW_CHUNK == SL_MAX_PAYLOAD)
    check("crc32 is IEEE / zlib", firmware.crc32(b"123456789") == 0xCBF43926)
    check("Ganymede app window 0x4000 + 240 KB",
          firmware.GANYMEDE_APP_BASE == 0x4000 and firmware.GANYMEDE_IMAGE_MAX == 0x3C000
          and firmware.GANYMEDE_APP_BASE + firmware.GANYMEDE_IMAGE_MAX == 0x40000)


def test_europa(tmp: Path) -> None:
    print("Europa (AX8052): 16-bit transfer unchanged")
    image = europa_image()
    hexpath = write(tmp, "shelfkit-europa-test.hex", to_hex({0: image}))
    check("hex_to_binary from 0", firmware.hex_to_binary(hexpath.read_text()) == image)
    check("load_image_at -> base 0", firmware.load_image_at(hexpath) == (image, 0))
    got, entry = firmware.check_image(hexpath)
    check("check_image: image and LJMP entry", got == image and entry == 0x021B, hex(entry))
    check("not a 24-bit transfer", not firmware.is_24bit(image))
    check("erase_s 0 (FLASH_ERASE_SETTLE_S covers it)", firmware.erase_s(image) == 0.0)
    for chunk in (firmware.SM_FW_CHUNK, firmware.SM_FW_CHUNK_BIG):
        new = list(firmware.frames(image, chunk))
        check(f"frames(chunk={chunk}) byte-identical to before",
              new == list(legacy_frames(image, chunk)))
    small = list(firmware.frames(image))
    check("BEGIN/CHUNK/END opcodes", small[0][0] == 4 and small[1][0] == 5 and small[-1] == b"\x06")
    check("every 16-bit frame <= 31 bytes", max(map(len, small)) <= SL_MAX_PAYLOAD)
    check("file_info / file_board",
          (firmware.file_info(hexpath) or {}).get("text") == "1.2.3-68"
          and firmware.file_board(hexpath) == firmware.BOARD_EUROPA)
    check("check_board: Europa image -> Europa tag ok",
          firmware.check_board(image, 0x11) is None and firmware.check_board(image, None) is None)
    check("check_board: Europa image -> Ganymede tag refused",
          "Ganymede" in (firmware.check_board(image, 0x13) or ""))

    bad = bytearray(image)
    bad[0] = 0x75
    msg = raises(firmware.check_image, write(tmp, "nojump.hex", to_hex({0: bytes(bad)})))
    check("no reset jump refused as before", msg and "not a reset jump" in msg, msg)
    big = europa_image(firmware.IMAGE_MAX + 1)
    msg = raises(firmware.check_image, write(tmp, "big.hex", to_hex({0: big})))
    check("over IMAGE_MAX refused as before", msg and "OTA window allows 42992" in msg, msg)
    msg = raises(firmware.check_image,
                 write(tmp, "high.hex", to_hex({0: image, 0x12000: b"\x00" * 16})))
    check("AX8052 data above 64 KB: same error as before",
          msg and "outside the 64 KB flash" in msg, msg)
    msg = raises(firmware.hex_to_binary, to_hex({0x10000000: b"\x01" * 32}))
    check("hex_to_binary default still refuses > 64 KB", msg and "64 KB" in msg, msg)
    rp = write(tmp, "shelfkit-rp2350.hex", to_hex({0x10000000: stamps(0xA3) + b"\0" * 64}))
    check("file_board still scans an RP2350 image at 0x10000000", firmware.file_board(rp) == 0xA3)

    release = SERVER.parent / "Release" / "shelfkit-europa-latest.hex"
    if release.is_file():
        img, _e = firmware.check_image(release)
        check("Release europa-latest: 16-bit frames identical to before",
              list(firmware.frames(img)) == list(legacy_frames(img)))
    full = SERVER.parent / "Release" / "shelfkit-europa-full-latest.hex"
    if full.is_file():
        check("Release europa-full refused for OTA", raises(firmware.check_image, full) is not None)


def test_ganymede(tmp: Path) -> None:
    print("Ganymede (EFR32FG22): 24-bit transfer")
    app = ganymede_app()
    check("test image is over 64 KB", len(app) > 0xFFFF)
    text = to_hex({firmware.GANYMEDE_APP_BASE: app})
    check("test .hex uses extended linear address records", ":020000040001F9" in text)
    path = write(tmp, "shelfkit-ganymede-test.hex", text)

    check("hex_to_binary(max 0x40000, base 0x4000)",
          firmware.hex_to_binary(text, 0x40000, 0x4000) == app)
    check("load_image_at -> (app, 0x4000)", firmware.load_image_at(path) == (app, 0x4000))
    got, reset = firmware.check_image(path)
    check("check_image returns the app and its reset vector",
          got == app and reset == 0x00004101, hex(reset))
    check("SKBD 0x13", firmware.board_info(app) == firmware.BOARD_GANYMEDE)
    check("check_board: Ganymede tag ok", firmware.check_board(app, 0x13) is None)
    check("check_board: Europa tag refused", "Europa" in (firmware.check_board(app, 0x11) or ""))
    check("check_board: unreported tag (assumed Europa) refused",
          firmware.check_board(app, None) is not None)
    check("file_info on a > 64 KB .hex",
          (firmware.file_info(path) or {}).get("text") == "1.2.3-77", firmware.file_info(path))
    check("file_board on a > 64 KB .hex", firmware.file_board(path) == 0x13)

    # the transfer
    check("is_24bit", firmware.is_24bit(app))
    for chunk, want in ((firmware.SM_FW_CHUNK, 27), (firmware.SM_FW_CHUNK24, 27), (16, 16),
                        (firmware.SM_FW_CHUNK_BIG, 128)):
        payloads = list(firmware.frames(app, chunk))
        begin, end, chunks = payloads[0], payloads[-1], payloads[1:-1]
        ok_begin = (len(begin) == 8 and begin[0] == 21
                    and int.from_bytes(begin[1:4], "little") == len(app)
                    and int.from_bytes(begin[4:8], "little") == zlib.crc32(app) & 0xFFFFFFFF)
        check(f"chunk={chunk}: BEGIN24 = op, LE24 length, LE32 CRC-32", ok_begin, begin.hex())
        check(f"chunk={chunk}: every CHUNK24 is op 22 + LE24 offset + {want} bytes",
              all(p[0] == 22 for p in chunks)
              and all(len(p) == 4 + want for p in chunks[:-1])
              and [int.from_bytes(p[1:4], "little") for p in chunks]
              == list(range(0, len(app), want)))
        check(f"chunk={chunk}: END = [6]", end == b"\x06")
        check(f"chunk={chunk}: reassembles to the image", reassemble24(payloads) == app)
        if chunk <= firmware.SM_FW_CHUNK:
            check(f"chunk={chunk}: every frame <= 31 bytes (Juno)",
                  max(map(len, payloads)) <= SL_MAX_PAYLOAD, max(map(len, payloads)))
    check("frames_24 default is 27-byte chunks",
          list(firmware.frames_24(app)) == list(firmware.frames(app)))
    check("offsets past 64 KB are carried in 3 bytes",
          any(int.from_bytes(p[1:4], "little") > 0xFFFF for p in list(firmware.frames(app))[1:-1]))
    small = ganymede_app(20_000)
    check("a small Ganymede image (< 64 KB) is still 24-bit (board 0x13)",
          list(firmware.frames(small))[0][0] == 21)
    anon = bytes(range(256)) * 300                  # 76.8 KB, no board id
    check("any image over 64 KB goes 24-bit", list(firmware.frames(anon))[0][0] == 21)
    secs = firmware.erase_s(app)
    check("erase_s ~45 ms per 4 KB sector", abs(secs - 25 * 0.045) < 1e-9, secs)

    # refused images
    full_text = to_hex({0: ganymede_bootloader(), firmware.GANYMEDE_APP_BASE: app})
    full = write(tmp, "shelfkit-ganymede-full-test.hex", full_text)
    msg = raises(firmware.check_image, full)
    check("factory bootloader+app image refused for OTA",
          msg and "full bootloader+app image" in msg and "shelfkit-ganymede-*.hex" in msg, msg)
    check("load_image_at on the factory image -> base 0",
          firmware.load_image_at(full)[1] == 0)
    check("file_info / file_board on the factory image",
          (firmware.file_info(full) or {}).get("text") == "1.2.3-77"
          and firmware.file_board(full) == 0x13)
    lone = write(tmp, "app-at-0.hex", to_hex({0: ganymede_app(30_000, reset=0x101)}))
    check("an EFR32 image linked at 0 (no bootloader) refused",
          "full bootloader+app" in (raises(firmware.check_image, lone) or ""))
    full_bin = write(tmp, "full.bin", ganymede_bootloader() + b"\xff" * 0x1000 + app)
    check("a factory .bin (reset vector in the bootloader) refused",
          "full bootloader+app" in (raises(firmware.check_image, full_bin) or ""))
    app_bin = write(tmp, "app.bin", app)
    check("an app .bin is taken at 0x4000", firmware.check_image(app_bin) == (app, 0x4101))

    cases = {
        "SP outside SRAM": (ganymede_app(sp=0x30000000), "stack pointer"),
        "SP past 32 KB SRAM": (ganymede_app(sp=0x20008004), "stack pointer"),
        "SP not aligned": (ganymede_app(sp=0x20007FFE), "stack pointer"),
        "reset without Thumb bit": (ganymede_app(reset=0x4100), "reset vector"),
        "reset in the bootloader": (ganymede_app(reset=0x3001), "reset vector"),
    }
    for name, (img, why) in cases.items():
        p = write(tmp, f"bad-{len(name)}-{why[0]}.hex", to_hex({0x4000: img}))
        msg = raises(firmware.check_image, p)
        check(f"vector table: {name} refused", msg and why in msg, msg)
    huge = write(tmp, "huge.bin", ganymede_app(firmware.GANYMEDE_IMAGE_MAX + 4))
    msg = raises(firmware.check_image, huge)
    check("over 240 KB refused", msg and "OTA window allows 245760" in msg, msg)
    over = write(tmp, "over.hex", to_hex({0x4000: ganymede_app(0x3C000), 0x40000: b"\0" * 16}))
    msg = raises(firmware.check_image, over)
    check("Ganymede data past 256 KB refused", msg and "256 KB" in msg, msg)


def test_dump_range() -> None:
    print("flash read-back range")
    check("Ganymede: W25Q80, 1 MB", flashdump.flash_size(0x13) == 0x100000)
    check("Europa / unknown: the default", flashdump.flash_size(0x11) == flashdump.FLASH_DEFAULT
          and flashdump.flash_size(None, 0x10000) == 0x10000)
    req = flashdump.request_payload(0xFF000, 4096)
    check("a page near the top of 1 MB fits the 24-bit request",
          req == bytes([9, 0x00, 0xF0, 0x0F, 0x00, 0x10]), req.hex())


def test_app(tmp: Path) -> None:
    print("server wiring")
    from shelfkit import app as app_mod
    from shelfkit.serial_link import PortSpec

    a = app_mod.App([PortSpec("hub", "FWTEST")], False, store=None)
    gany, euro = 0x0213, 0x0111
    a.tag_meta[gany] = {"alias": None, "notes": None, "board": 0x13}
    a.tag_meta[euro] = {"alias": None, "notes": None, "board": 0x11}
    app = ganymede_app()
    path = write(tmp, "shelfkit-ganymede-app.hex", to_hex({0x4000: app}))
    full = write(tmp, "shelfkit-ganymede-full-x.hex",
                 to_hex({0: ganymede_bootloader(), 0x4000: app}))

    r = a.flash_firmware(gany, str(path))
    check("Ganymede app to a Ganymede tag passes every check (stops at the closed port)",
          not r["ok"] and "port first" in r["error"], r)
    r = a.flash_firmware(gany, str(full))
    check("factory image refused by flash_firmware", "full bootloader+app" in r.get("error", ""), r)
    r = a.flash_firmware(euro, str(path))
    check("Ganymede image refused for a Europa tag", "Ganymede" in r.get("error", ""), r)
    r = a.mc_update([gany], str(path))
    check("multicast refuses a 24-bit image", "one at a time" in r.get("error", ""), r)

    r = a.read_flash(gany, 0, 0x100000)
    check("1 MB read-back allowed for Ganymede", "outside" not in r.get("error", ""), r)
    r = a.read_flash(gany, 0xFF000, 0x1001)
    check("past 1 MB refused", "outside the flash" in r.get("error", ""), r)
    r = a.read_flash(euro, 0, 0x10001)
    check("Europa keeps the 64 KB limit", "outside the flash" in r.get("error", ""), r)


def main() -> int:
    with tempfile.TemporaryDirectory() as folder:
        tmp = Path(folder)
        test_constants()
        test_europa(tmp)
        test_ganymede(tmp)
        test_dump_range()
        test_app(tmp)
    print("ALL PASS" if not FAILED else f"FAILED: {', '.join(FAILED)}")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
