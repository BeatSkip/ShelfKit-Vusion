#!/usr/bin/env python3
"""shelfkit-server.py - browser UI for the ShelfKit hub and tags.

Serves a local web page with one pane per serial port (its own log, baud rate,
Open/Close, Clear, and DTR / Reset controls) and a bar that pushes an image to a
tag picked from the ones that announced themselves:

    python ShelfKit-Server/shelfkit-server.py hub=COM4 tag=COM3
    python ShelfKit-Server/shelfkit-server.py hub=COM4          # second pane free
    python ShelfKit-Server/shelfkit-server.py --baud 115200 hub=COM4 tag=COM3
    python ShelfKit-Server/shelfkit-server.py --no-browser --port 9000
    python ShelfKit-Server/shelfkit-server.py --list

Ports named on the command line are opened at startup; ports only picked up from
the auto-detected list are pre-filled but left closed, so nothing is grabbed
without asking. The page listens on every interface (0.0.0.0) by default, so
other machines on the LAN can open it. It can drive serial ports and flash tags,
so keep it off untrusted networks, or pass --host 127.0.0.1 to allow only this
machine.

Both handshake lines start RELEASED (DTR low, RTS low). On this tag DTR is the
BOOT pin and RTS is the RESET line, so that is the state which neither resets the
board nor drops it into the bootloader. Per pane, "DTR" is a level toggle and
"Reset" is a push button that pulses RTS for 100 ms.

On a Raspberry Pi (or any Linux with a GPIO chip) RESET and BOOT can be wired to GPIO
pins instead; everything that pulses RTS or holds DTR, the flasher included, then
drives the pins:

    python ShelfKit-Server/shelfkit-server.py hub=/dev/ttyAMA0 --gpio-reset 17 --gpio-boot 27

[Copy logs] merges both panes by arrival time and puts them on the clipboard;
[Save log] downloads the same text. [Send] closes the hub pane's port for the
duration of the transfer (one serial port cannot serve two owners) and reopens
it afterwards; the rotation is picked to fit the panel rather than assumed.

Requires pyserial (the page itself is plain HTML/JS, served from the standard
library) and pillow for the image conversion:

    pip install -r ShelfKit-Server/requirements.txt
"""

from __future__ import annotations

import argparse
import os
import sys
import threading
import time
import webbrowser
from pathlib import Path

SERVER_DIR = Path(__file__).resolve().parent
if str(SERVER_DIR) not in sys.path:
    sys.path.insert(0, str(SERVER_DIR))

try:
    import serial  # noqa: F401 - only to fail with a helpful message
except ImportError:  # pragma: no cover - environment check
    sys.exit(
        "pyserial is required:  pip install -r ShelfKit-Server/requirements.txt"
    )

from shelfkit import gpio_lines, supervisor, webapp  # noqa: E402 - after the sys.path fix above
from shelfkit.app import App, build_specs  # noqa: E402
from shelfkit.serial_link import DEFAULT_BAUD, available_ports  # noqa: E402
from shelfkit.store import Store  # noqa: E402

DEFAULT_DB = SERVER_DIR / "data" / "shelfkit.db"


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument(
        "ports", nargs="*", metavar="[NAME=]PORT", help="up to two, e.g. hub=COM4 tag=COM3"
    )
    ap.add_argument(
        "--baud", type=int, default=DEFAULT_BAUD, help=f"initial baud rate (default {DEFAULT_BAUD})"
    )
    ap.add_argument("--host", default="0.0.0.0",
                    help="bind address (default 0.0.0.0, every interface; "
                         "127.0.0.1 = this machine only)")
    ap.add_argument(
        "--port", type=int, default=8765, help="HTTP port, 0 picks a free one (default 8765)"
    )
    ap.add_argument("--no-browser", action="store_true", help="do not open a browser window")
    ap.add_argument(
        "--db",
        default=str(DEFAULT_DB),
        metavar="PATH",
        help=f"state database (default {DEFAULT_DB.relative_to(SERVER_DIR.parent)})",
    )
    ap.add_argument(
        "--no-store", action="store_true", help="run without persistence (nothing is written)"
    )
    ap.add_argument("--hub-display", action="store_true",
                    help="show the connected tags' serial numbers on the hub's own panel "
                         "(needs a hub built with the serial image command, banner show=1)")
    ap.add_argument("--hub-display-timeout", type=int, metavar="SECONDS",
                    help="drop a tag from the hub panel after this much silence (default 300)")
    ap.add_argument("--hub-display-interval", type=int, metavar="SECONDS",
                    help="shortest time between two redraws of the hub panel (default 60)")
    ap.add_argument("--hub-display-title", metavar="TEXT", help="header of the hub panel")
    ap.add_argument("--list", action="store_true", help="list serial ports and exit")
    ap.add_argument(
        "--no-supervise", action="store_true",
        help="run directly without the restart supervisor (POST /api/admin/restart disabled)",
    )
    gpio_lines.add_arguments(ap, panes=True)
    args = ap.parse_args(argv)

    if args.list:
        for device, description in available_ports():
            print(f"{device}  {description}")
        return 0
    if len(args.ports) > 2:
        ap.error("this tool opens exactly two ports")

    # By default run under the tiny restart supervisor so local tooling / MCP can
    # trigger a clean restart (COM ports + SQLite closed first, then respawned in this console).
    supervised = supervisor.consume_supervised_env()
    if not args.no_supervise and not supervised:
        raw_argv = list(sys.argv[1:]) if argv is None else list(argv)
        return supervisor.run_supervised(Path(__file__).resolve(), raw_argv)

    store = None
    if not args.no_store:
        try:
            store = Store(args.db)
        except Exception as exc:  # noqa: BLE001 - a broken db must not stop the console
            print(f"cannot open the state database {args.db}: {exc}", file=sys.stderr)
            print("starting without persistence (--no-store does this on purpose)",
                  file=sys.stderr)

    specs, auto_open = build_specs(args.ports, args.baud)
    try:
        gpio_pins = gpio_lines.apply_arguments(args, {s.name: s.port for s in specs})
    except gpio_lines.GpioError as exc:
        print(f"GPIO: {exc}", file=sys.stderr)
        return 1
    display = {}
    if args.hub_display:
        display["enabled"] = True
    if args.hub_display_timeout:
        display["timeout_s"] = args.hub_display_timeout
    if args.hub_display_interval:
        display["min_interval_s"] = args.hub_display_interval
    if args.hub_display_title:
        display["title"] = args.hub_display_title
    app = App(specs, auto_open, store=store, display_opts=display or None,
              gpio_locked={s.name for s in specs if gpio_lines.mapped(s.port)})
    inkhost = app.start_inkservices()      # InkServices apps in inkapps/ (needs the store)
    if inkhost is not None:
        inkhost.start_scheduler()          # @app.every timers; stopped by inkhost.close()

    try:
        server = webapp.make_server(app, args.host, args.port)
    except OSError as exc:
        print(f"cannot listen on {args.host}:{args.port} - {exc}", file=sys.stderr)
        return 1

    host, port = server.server_address[:2]
    # 0.0.0.0 is not a URL you can open; show the loopback address instead and
    # mention what it is actually bound to.
    shown = "127.0.0.1" if host in ("0.0.0.0", "::") else host
    url = f"http://{shown}:{port}/"
    bind = "" if shown == host else (
        f"  (listening on {host}:{port}, from other machines http://{webapp.lan_address()}:{port}/)")
    # flush=True so the URL is visible when the output is piped, not just on a
    # terminal (python block-buffers stdout otherwise).
    print(f"ShelfKit server on {url}{bind}", flush=True)
    for pane in app.panes.values():
        if not pane.removed:
            print(f"  {pane.spec.name:<6} {pane.spec.port or '(no port)':<12} {pane.worker.status}",
                  flush=True)
    for pins in gpio_pins:
        print(f"  GPIO   {pins.port}: {pins.describe()}", flush=True)
    print(f"state: {args.db if store is not None else 'not persisted'}", flush=True)
    if inkhost is not None:
        loaded = inkhost.loaded.values()
        ok = [a.id for a in loaded if a.app]
        bad = [f"{a.id} ({a.error})" for a in loaded if not a.app]
        print(f"apps: {', '.join(ok) or 'none'}" + (f"; failed: {'; '.join(bad)}" if bad else ""),
              flush=True)
    if inkhost is not None:
        base, local = app.tag_page_base()
        print(f"tag pages: {base}/tag/<ID>  (what a tag's NFC link opens)", flush=True)
        if local:
            print("  only this computer can open that: forward /tag/ from a reverse proxy "
                  "and enter the proxy's address under Settings > Address phones use",
                  flush=True)
    print("Ctrl+C to stop", flush=True)

    if not args.no_browser:
        threading.Timer(0.4, webbrowser.open, args=(url,)).start()

    restart_flag = threading.Event()
    app.supervised = supervised

    def _trigger_restart() -> None:
        if restart_flag.is_set():
            return
        restart_flag.set()
        # Delay slightly so the HTTP 200 JSON reply finishes flushing before shutdown.
        threading.Timer(0.15, server.shutdown).start()

    if app.supervised:
        app._restart_cb = _trigger_restart

    try:
        server.serve_forever(poll_interval=0.2)
    except KeyboardInterrupt:
        print()
    finally:
        for pane in app.panes.values():
            # If the hub was auto-negotiated to fast baud (460800), revert it to its base
            # baud (115200) before closing the port so the next start finds it cleanly.
            if pane.worker.is_open and pane.worker.live_baud > pane.spec.baud:
                pane.worker.write(b"H1\n")
                time.sleep(0.08)
            pane.worker.close()
        server.server_close()
        if inkhost is not None:
            inkhost.close()
        if store is not None:
            app._event("stop", None, "server restarting" if restart_flag.is_set() else "server stopped")
            store.close()
        print("restarting..." if restart_flag.is_set() else "stopped", flush=True)
    return supervisor.RESTART_EXIT_CODE if restart_flag.is_set() else 0


if __name__ == "__main__":
    sys.exit(main())
