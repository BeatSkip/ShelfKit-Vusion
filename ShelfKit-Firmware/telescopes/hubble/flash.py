#!/usr/bin/env python3
"""Flash ShelfKit Hubble (WCH CH552T) from an Intel HEX image via ch55xtool.

Usage:
    python flash.py                      # flash Release/shelfkit-hubble-latest.hex
    python flash.py --port COM6          # kick COM6 into bootloader first (BOOT + 1200-baud touch)
    python flash.py --hex path/to.hex    # flash a specific .hex file

Windows note:
    The CH552 ROM bootloader (VID_4348&PID_55E0) requires the WinUSB driver
    (bind once via Zadig -> Options -> List All Devices -> Unknown Device #1
    / 4348:55E0 -> WinUSB -> Install Driver).
"""

import argparse
import os
import pathlib
import sys
import tempfile
import time

REPO_ROOT = pathlib.Path(__file__).resolve().parents[3]
DEFAULT_HEX = REPO_ROOT / "Release" / "shelfkit-hubble-latest.hex"
MAX_CODE_BYTES = 14336  # CH552 flash is 16 KB; top 2 KB (0x3800) is ROM bootloader


def hex_to_bin(hex_path: pathlib.Path) -> bytes:
    mem: dict[int, int] = {}
    hi = 0
    for line in hex_path.read_text(encoding="ascii").splitlines():
        line = line.strip()
        if not line.startswith(":"):
            continue
        n = int(line[1:3], 16)
        addr = int(line[3:7], 16)
        rt = int(line[7:9], 16)
        data = bytes.fromhex(line[9 : 9 + 2 * n])
        if rt == 0:
            for i, b in enumerate(data):
                mem[(hi << 16) + addr + i] = b
        elif rt == 4:
            hi = int.from_bytes(data, "big")
        elif rt == 1:
            break
    if not mem:
        raise SystemExit(f"Empty Intel HEX file: {hex_path}")
    span = max(mem) + 1
    if span > MAX_CODE_BYTES:
        raise SystemExit(
            f"Image span {span} bytes exceeds CH552 application limit ({MAX_CODE_BYTES})"
        )
    buf = bytearray([0xFF] * span)
    for a, b in mem.items():
        buf[a] = b
    return bytes(buf)


def kick_bootloader(port: str) -> None:
    import serial

    # Try Hubble's own ASCII BOOT command first (harmless if ch55xduino is running),
    # then a 1200-baud DTR=0 touch for ch55xduino / Arduino-style CDC firmware.
    try:
        with serial.Serial(port, 115200, timeout=0.2, write_timeout=0.5) as s:
            s.write(b"\r\nBOOT\r\n")
            s.flush()
            time.sleep(0.15)
    except Exception:
        pass
    try:
        with serial.Serial(port, 1200, timeout=0.2, write_timeout=0.5) as s:
            s.dtr = False
            time.sleep(0.12)
    except Exception:
        pass


def patch_libusb_backend() -> None:
    """Ensure pyusb uses libusb_package's bundled libusb-1.0.dll on Windows."""
    try:
        import libusb_package
        import usb.core
    except ImportError:
        return
    backend = libusb_package.get_libusb1_backend()
    if backend is None:
        return
    orig_find = usb.core.find

    def _find(*args, **kwargs):
        kwargs.setdefault("backend", backend)
        return orig_find(*args, **kwargs)

    usb.core.find = _find


def wait_for_bootloader(timeout_s: float) -> bool:
    import usb.core

    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        dev = usb.core.find(idVendor=0x4348, idProduct=0x55E0)
        if dev is not None:
            return True
        time.sleep(0.2)
    return False


def main() -> int:
    ap = argparse.ArgumentParser(description="Flash ShelfKit Hubble (CH552T) firmware.")
    ap.add_argument("--hex", type=pathlib.Path, default=DEFAULT_HEX, help="Intel HEX image")
    ap.add_argument("--port", default="", help="COM port to kick into ROM bootloader first")
    ap.add_argument("--wait", type=float, default=12.0, help="Seconds to wait for 4348:55E0")
    args = ap.parse_args()

    if not args.hex.is_file():
        print(f"HEX not found: {args.hex}", file=sys.stderr)
        return 1

    raw = hex_to_bin(args.hex)
    print(f"Loaded {args.hex.name}: {len(raw)} bytes (limit {MAX_CODE_BYTES})")

    patch_libusb_backend()

    if args.port:
        print(f"Triggering ROM bootloader on {args.port}...")
        kick_bootloader(args.port)

    print("Waiting for WCH ROM bootloader (VID_4348&PID_55E0)...")
    if not wait_for_bootloader(args.wait):
        print(
            "Did not find USB 4348:55E0 via libusb.\n"
            "  - Hold BOOT (P3.6 high) while plugging in, or pass --port COMx.\n"
            "  - On Windows, bind WinUSB to 4348:55E0 once with Zadig.",
            file=sys.stderr,
        )
        return 2

    from ch55xtool import ch55xtool

    fd, tmp_bin = tempfile.mkstemp(prefix="hubble-", suffix=".bin")
    os.close(fd)
    try:
        pathlib.Path(tmp_bin).write_bytes(raw)
        sys.argv = ["ch55xtool", "-f", tmp_bin, "--verify_flash", "-r"]
        try:
            ch55xtool.main()
        except Exception as exc:
            # On CH552 BTVER 02.50, -r resets immediately into the app before replying
            # to the End packet, which raises libusb ENODEV (errno 19) after verify passed.
            if getattr(exc, "errno", None) == 19:
                print(" Restarted into Hubble application.")
            else:
                raise
    finally:
        try:
            os.remove(tmp_bin)
        except OSError:
            pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
