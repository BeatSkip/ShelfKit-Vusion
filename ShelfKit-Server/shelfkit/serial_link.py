"""Serial ports and their reader threads - no UI in here.

One `SerialWorker` owns one port and one reader thread. Every complete line the
board prints is handed to a callback, so whatever is displaying it (the web UI)
does not have to poll a queue.
"""

from __future__ import annotations

import os
import re
import sys
import threading
from dataclasses import dataclass
from typing import Callable

import serial
from serial.tools import list_ports

try:
    from . import gpio_lines, win_ports
except ImportError:     # imported as a script module (hubhost.py run directly)
    import gpio_lines
    import win_ports

# The applications' rate (shelfhw.c). The bootloader on the same wire still runs at
# 38400, so its few boot lines show up here as noise - see "The two line rates".
DEFAULT_BAUD = 115200
READ_TIMEOUT_S = 0.05


@dataclass
class PortSpec:
    """One pane's device: a display name, the port and the line speed."""

    name: str
    port: str
    baud: int = DEFAULT_BAUD
    guessed: bool = False       # a detected port nobody asked for, filled in at startup


# The Raspberry Pi's names for its header UART (GPIO14/15) and the second one. pyserial
# lists neither: they are symlinks, and the mini UART behind them (ttyS0) is a "platform"
# device, which its Linux lister skips.
PI_UART_ALIASES = ("/dev/serial0", "/dev/serial1")


# The USB ids of the fleet's CDC boards: a name for a port whose product string is missing
# or generic. Juno's id is TI's own for a CC2531 CDC device.
USB_BOARDS = {
    (0x0451, 0x16A8): "Juno (CC2531)",
    (0xCAFE, 0x4013): "Hubble (INA219)",
    (0xCAFE, 0x4012): "Voyager (RP2350)",
}
# Descriptions that say nothing about which board it is
GENERIC_DESCRIPTIONS = ("", "usb serial device", "usb serial", "usb serial port", "usb device",
                        "usb composite device", "cdc", "cdc acm", "virtual com port", "n/a")
RE_USB_INSTANCE = re.compile(r"^USB\\VID_([0-9A-F]{4})&PID_([0-9A-F]{4})", re.I)
RE_COM_SUFFIX = re.compile(r"\s*\(COM\d+\)\s*$", re.I)


def _usb_ids(instance: str) -> tuple[int, int] | None:
    match = RE_USB_INSTANCE.match(instance)
    return (int(match.group(1), 16), int(match.group(2), 16)) if match else None


def _record_for(info, records: list):
    """The PnP record of one pyserial port, or None. The COM number alone is not enough:
    two devices can have the same one, so the USB ids (or the instance id, which is
    pyserial's hwid for anything not USB) must fit too."""
    same = [r for r in records if r.com.casefold() == info.device.casefold()]
    vid, pid = getattr(info, "vid", None), getattr(info, "pid", None)
    if vid is not None:
        same = [r for r in same if _usb_ids(r.instance) == (vid, pid)]
        serial_no = (getattr(info, "serial_number", None) or "").casefold()
        exact = [r for r in same if serial_no
                 and r.instance.rpartition("\\")[2].casefold() == serial_no]
        return (exact or same or [None])[0]
    hwid = (info.hwid or "").casefold()
    exact = [r for r in same if r.instance.casefold() == hwid]
    if exact:
        return exact[0]
    same = [r for r in same if _usb_ids(r.instance) is None]
    return same[0] if len(same) == 1 else None


def _windows_ports(infos: list, records: list) -> list[tuple[str, str]]:
    """pyserial's ports with the names the boards report, and a USB port that shares its
    COM number with another device under its own device path."""
    count: dict[str, int] = {}
    for info in infos:
        com = info.device.casefold()
        count[com] = count.get(com, 0) + 1
    out = []
    for info in infos:
        device, description = info.device, info.description or ""
        record = _record_for(info, records)
        ids = ((info.vid, info.pid) if getattr(info, "vid", None) is not None
               else _usb_ids(record.instance) if record else None)
        name = RE_COM_SUFFIX.sub("", description)
        if ids is not None:
            reported = record.bus_desc if record else ""
            if reported.casefold() in GENERIC_DESCRIPTIONS:
                reported = ""
            if ids in USB_BOARDS or name.casefold() in GENERIC_DESCRIPTIONS:
                known = USB_BOARDS.get(ids)
                if known and reported.startswith("ShelfKit") \
                        and known.split()[0].casefold() not in reported.casefold():
                    reported = ""       # our firmware from before the fleet names
                name = reported or known or name
        if ids is not None and record and record.path and count[device.casefold()] > 1:
            out.append((record.path, f"{name} ({device} \u2014 USB direct)"))
        elif name != RE_COM_SUFFIX.sub("", description):
            out.append((device, f"{name} ({device})"))
        else:
            out.append((device, description))
    return out


def available_ports() -> list[tuple[str, str]]:
    """(device, description) for everything pyserial can see, for the pickers.

    On Windows the description carries the board's own USB product string, and a USB port
    that shares its COM number with another device is listed by its device path."""
    infos = list(list_ports.comports())
    found = [(p.device, p.description or "") for p in infos]
    if sys.platform == "win32":
        try:
            return _windows_ports(infos, win_ports.records())
        except Exception:  # noqa: BLE001 - the plain list always works
            return found
    aliases = []
    for alias in PI_UART_ALIASES:
        if os.path.exists(alias):
            target = os.path.realpath(alias)
            aliases.append((alias, f"Raspberry Pi UART ({os.path.basename(target)})"))
            found = [(dev, desc) for dev, desc in found if os.path.realpath(dev) != target]
    return aliases + found


def resolve_port(port: str) -> str:
    """What to hand to the OS for `port`. A COM number that a USB device shares with
    something else (a Bluetooth port) becomes that USB device's own path: opening the
    number would get either one. Everything else is returned unchanged."""
    if sys.platform != "win32" or not re.fullmatch(r"COM\d+", port.strip(), re.I):
        return port
    same = [r for r in win_ports.records() if r.com.casefold() == port.strip().casefold()]
    usb = [r for r in same if _usb_ids(r.instance) and r.path]
    return usb[0].path if len(same) > 1 and len(usb) == 1 else port


def port_id(port: str) -> str:
    """One name per physical port, to compare two spellings of it: on Windows a COM number
    and the device path of the same device come out equal."""
    text = resolve_port((port or "").strip()).casefold()
    if sys.platform == "win32" and text:
        for record in win_ports.records():
            if text in (record.com.casefold(), record.path.casefold()):
                return record.path.casefold()
    return text


def usb_board(port: str) -> str | None:
    """The fleet board behind a port by its USB ids ("Juno (CC2531)"), or None."""
    try:
        if sys.platform == "win32":
            want = port_id(port)
            for record in win_ports.records():
                if record.path.casefold() == want:
                    return USB_BOARDS.get(_usb_ids(record.instance))
            return None
        for info in list_ports.comports():
            if info.device == port or os.path.realpath(info.device) == os.path.realpath(port):
                return USB_BOARDS.get((info.vid, info.pid))
    except Exception:  # noqa: BLE001 - only a hint
        pass
    return None


def _set_line(ser, line: str, value: bool) -> bool:
    """Set DTR/RTS, tolerating adapters and URL handlers that refuse it.

    When the port has GPIO pins for its reset/boot (gpio_lines, --gpio-reset/--gpio-boot
    on a Raspberry Pi), the pin is driven instead and the adapter's own line is kept
    released. NotImplementedError is in the list because pyserial's virtual ports
    (loop://, socket://) implement no modem-control lines at all.
    """
    pin = gpio_lines.pin_for(getattr(ser, "port", None), line)
    if pin is not None:
        try:
            pin.drive(value)
        except OSError:
            return False
        value = False
    try:
        setattr(ser, line, value)
        return True
    except (OSError, ValueError, NotImplementedError, serial.SerialException):
        return pin is not None


def _make_serial(spec: PortSpec):
    """A configured but not yet opened port. Accepts pyserial URLs as well."""
    if "://" in spec.port:
        return serial.serial_for_url(
            spec.port,
            do_not_open=True,
            baudrate=spec.baud,
            timeout=READ_TIMEOUT_S,
            write_timeout=0.5,
            dsrdtr=False,
            rtscts=False,
        )
    ser = serial.Serial()
    ser.port = resolve_port(spec.port)
    ser.baudrate = spec.baud
    ser.timeout = READ_TIMEOUT_S
    ser.write_timeout = 0.5
    # Keep the handshake lines ours: never let the driver auto-drive them.
    ser.dsrdtr = False
    ser.rtscts = False
    return ser


class SerialWorker:
    """Owns one serial port plus its reader thread; safe to drive from a request."""

    def __init__(self, spec: PortSpec, on_line: Callable[[str], None] | None = None) -> None:
        self.spec = spec
        self.live_baud: int = spec.baud
        self.ser = None
        self.on_line = on_line
        self.error: str | None = None
        self.rx_bytes = 0
        self.rx_lines = 0
        # DTR = BOOT pin, RTS = RESET line. Released = False, for both.
        self.dtr = False
        self.rts = False
        self.lost = False
        # open()/close() are called from request threads; serialise them.
        self._io_lock = threading.Lock()
        self._thread: threading.Thread | None = None
        self._stop = threading.Event()

    # ── lifecycle ──────────────────────────────────────────────────────────
    @property
    def is_open(self) -> bool:
        return bool(self.ser is not None and self.ser.is_open)

    @property
    def status(self) -> str:
        if self.error:
            return f"error: {self.error}"
        if not self.is_open:
            return "closed"
        if self.lost:
            return "port lost"
        if self.live_baud != self.spec.baud:
            return f"open @ {self.live_baud} 8N1 (auto)"
        return f"open @ {self.spec.baud} 8N1"

    def open(self) -> None:
        with self._io_lock:
            if self.is_open:
                return
            self.error = None
            self.lost = False
            self._stop.clear()

            try:
                ser = _make_serial(self.spec)
            except (serial.SerialException, OSError, ValueError) as exc:
                self.error = str(exc)
                return
            # Best effort before open(): keeps the lines released from the start.
            _set_line(ser, "dtr", self.dtr)
            _set_line(ser, "rts", self.rts)
            try:
                ser.open()
            except (serial.SerialException, OSError, ValueError) as exc:
                self.error = str(exc)
                return

            self.ser = ser
            self.live_baud = self.spec.baud
            self._apply_lines()  # re-assert now the port is really open
            self._thread = threading.Thread(
                target=self._reader, name=f"rx-{self.spec.name}", daemon=True
            )
            self._thread.start()

    def close(self) -> None:
        with self._io_lock:
            self._stop.set()
            thread, self._thread = self._thread, None
            if thread is not None:
                thread.join(timeout=1.0)
            ser, self.ser = self.ser, None
            if ser is not None:
                try:
                    ser.close()
                except Exception:  # noqa: BLE001 - closing must never raise
                    pass

    # ── handshake lines ────────────────────────────────────────────────────
    def _apply_lines(self) -> None:
        if self.ser is None:
            return
        for line in ("dtr", "rts"):
            if not _set_line(self.ser, line, getattr(self, line)):
                self.error = f"{line.upper()} could not be set"

    def set_line(self, line: str, value: bool) -> None:
        """Drive DTR or RTS. Ignored (with a message) while the port is closed."""
        if not self.is_open:
            self.error = f"{line.upper()} needs an open port"
            return
        self.error = None
        setattr(self, line, value)
        self._apply_lines()

    def toggle(self, line: str) -> None:
        """Flip a line and leave it there - used for DTR, the level-held BOOT pin.

        RTS is not toggled: it is pulsed by App.pulse_reset(), because a reset
        line left asserted holds the board in reset.
        """
        self.set_line(line, not getattr(self, line))

    def set_baud(self, baud: int) -> bool:
        """Change the open port's line speed in place without closing it, so RTS/DTR
        never glitch. Returns False if closed or if the driver refuses that speed."""
        with self._io_lock:
            ser = self.ser
            if ser is None or not ser.is_open:
                return False
            try:
                ser.baudrate = int(baud)
            except (serial.SerialException, OSError, ValueError) as exc:
                self.error = str(exc)
                return False
            self.live_baud = int(baud)
            return True

    # ── writing ────────────────────────────────────────────────────────────
    def write(self, data: bytes) -> bool:
        """Send bytes to the board. False if the port is closed or the write failed.

        The hub's command channel and the image push both come through here.
        Keeping writes and reads on the *same* open port matters on these boards:
        every open() re-applies the modem lines, and a glitch on RTS is a reset
        pulse on the tag.
        """
        with self._io_lock:
            ser = self.ser
            if ser is None or not ser.is_open:
                self.error = "port is not open"
                return False
            try:
                ser.write(data)
                ser.flush()
            except (serial.SerialException, OSError, ValueError) as exc:
                self.error = str(exc)
                self.lost = True
                return False
            return True

    # ── reading ────────────────────────────────────────────────────────────
    def _reader(self) -> None:
        ser = self.ser
        buf = bytearray()
        while not self._stop.is_set():
            try:
                chunk = ser.read(ser.in_waiting or 1)
            except (serial.SerialException, OSError, TypeError) as exc:
                self.error = str(exc)
                self.lost = True
                break
            if not chunk:
                continue
            self.rx_bytes += len(chunk)
            buf += chunk
            while b"\n" in buf:
                raw, _, rest = bytes(buf).partition(b"\n")
                buf = bytearray(rest)
                self._emit(raw)
        if buf:  # a trailing line without a newline is still worth showing
            self._emit(bytes(buf))

    def _emit(self, raw: bytes) -> None:
        text = raw.decode("latin-1", "replace").rstrip("\r")
        if not text:
            return
        self.rx_lines += 1
        if self.on_line is not None:
            self.on_line(text)
