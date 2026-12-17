"""The web UI: a tiny JSON/HTTP front end over shelfkit.app.

Standard library only - `http.server` with one thread per request and one
long-lived poll connection per browser tab. The API is small and boring:

    GET  /                     the page
    GET  /app.js /style.css    its assets
    GET  /api/state            everything the UI needs to draw itself
    GET  /api/flash            the flash status and log, plus the .hex files in Release/
    POST /api/flash            {"method": "debugger"|"serial", "path": "...hex", "port": "COM5",
                               "allow_partial": false}  start flashing (one at a time); "port"
                               is any serial port ("pane": "tag" still works)
    POST /api/flash/cancel     stop it (the chip may be left half-programmed)
    GET  /api/voltage?tag=0100&since=<unix>&until=<unix>   a tag's voltage readings and drain
    GET  /api/events?tag=0100&limit=2000   one tag's own event log, oldest first
    GET  /api/diag/fleet?since=&until=&tags=0100,0101   every tag's drain, check-ins and pushes; firmware compared
    GET  /api/diag/band?since=&until=&exclude=0100   the fleet's normal voltage change (quartiles)
    GET  /api/diag/tag?tag=0100   one tag's last 24 h of check-ins and its recent queued commands
    GET  /api/power-runs?tag=0100   a tag's archived power measurements (+ where the current starts)
    GET  /api/power-runs?id=7       one archived measurement with its readings
    GET  /api/fw-history?tag=0100   which firmware a tag ran when: installs and every report
    POST /api/power-runs       {"tag": "0100", "reason": "battery"|"firmware"|"other", "note": ""}
                               archive the current measurement and start a new one
    POST /api/power-runs/delete    {"id": 7}
    GET  /api/aliases.csv      every tag's alias, notes, shelf and slot as a CSV download
    POST /api/aliases          {"csv": "hex_id,alias,..."}  apply a CSV (blank cells clear)
    POST /api/prefs            {"late_after_s": 330, ...}  page settings, validated and stored
    GET  /api/gpio             Settings > Raspberry Pi GPIO: {pi, chip, panes: [...]}
    POST /api/gpio             {"chip": "", "panes": {"hub": {"reset": "17", "boot": "27"}}}
    GET  /api/hub-display      the hub panel's tag list: config, ids on the glass, last result
    POST /api/hub-display      {"enabled": true, "timeout_s": 300, "min_interval_s": 60,
                               "title": "...", "show_alias": true, "stats": true,
                               "stats_interval_s": 1800, "rotate": 90, "refresh": true}
    GET  /api/poll?c=a:1:12&e=0  new log lines per pane, new events, and the state
    GET  /api/log              both logs merged, as plain text (optional ?tail=N&pane=hub&grep=...&format=json)
    GET  /api/admin/status     process pid, uptime, supervisor state (localhost only)
    POST /api/admin/restart    clean supervised restart (localhost only)
    GET  /api/preview.png?t=<key>&kind=original|device   a rendered frame
    POST /api/pane/<key>/open      {"port": "...", "baud": 115200}
    POST /api/pane/<key>/close
    POST /api/pane/<key>/clear
    POST /api/pane/<key>/line      {"line": "dtr"|"rts", "value": true|false}
    POST /api/pane/<key>/toggle    {"line": "dtr"}
    POST /api/pane/<key>/remove    close it, forget its port and GPIO pins (kept across restarts)
    POST /api/pane/<key>/add       {"port": "/dev/serial0", "baud": 115200} add it there and open
                                   (a key that does not exist yet makes a hub pane with that key)
    POST /api/hubs/add             {"port": "COM5", "baud": 115200, "name": ""} add another hub;
                                   answers with its pane "key"
    POST /api/pane/<key>/port      {"port": "COM5", "baud": 115200} move a listed pane to that port
    POST /api/pane/<key>/rename    {"label": "Living room"}  your own name for a hub; "" = none
    POST /api/pane/<key>/reset     one 100 ms RTS pulse
    POST /api/pane/<key>/send      {"text": "P", "hex": false, "eol": "lf"|"cr"|"crlf"|"none"}
                                   debug: write those bytes to the port, echoed in the log
    POST /api/cancel
    POST /api/tags/<hex>           {"alias": "...", "notes": "...", "grid_row": 1, "grid_col": 3}
    POST /api/tags/layout          {"tags": [{"hex", "grid_row", "grid_col"}], "shelf_names": {}}
    POST /api/tags/<hex>/assign    {"id": "0100"}  (empty = next free) over the hub port
    POST /api/tags/<hex>/flash     {"path": "Release/shelfkit-europa-....hex"}  OTA firmware update
    POST /api/firmware/multicast   {"tags": ["0100", ...], "path": "..."}  one broadcast, many tags
    POST /api/firmware/multicast/cancel
    POST /api/tags/<hex>/forget    delete the server's record of one tag
    POST /api/tags/<hex>/wipe      wipe the tag's flash and reset it into a new id
    POST /api/tags/<hex>/interval  {"seconds": 300}  idle check-in interval, stored on the tag
    POST /api/tags/<hex>/rail      {"mode": "hold"|"off"}  power mode: NFC tap or battery saver
    POST /api/tags/<hex>/radio     {"profile": 0..6}  the radio profile the tag keeps
    POST /api/radio/move           {"profile": 0..6}  queue that profile for every tag that takes it
    POST /api/tags/<hex>/nfc       {}  queue writing <phone address>/tag/<ID> to the tag's NFC chip
    POST /api/tags/<hex>/service   draw this tag's service label and push it
    POST /api/tags/<hex>/read      {"start": 0, "length": 12288} SPI flash read-back
    POST /api/queue/cancel         cancel every queued command, or {"id": 7} for one
    GET  /api/dump.bin /api/dump.txt   the last read-back
    POST /api/tags/forget          {"addrs": [...]} or {"not_seen_for": 600}

State that has to outlive the process lives in shelfkit/store.py (one SQLite
file): settings, tag metadata, rendered bitmaps and the event log.

make_server() binds to 127.0.0.1 unless told otherwise (the tests rely on it);
shelfkit-server.py passes 0.0.0.0 by default so the LAN can reach the page.
"""

from __future__ import annotations

import json
import mimetypes
import sys
import threading
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, unquote, urlparse

from .app import App
from .inkservices import phone as inkphone
from .inkservices import web as inkweb
from .inkservices import develop as inkdev
from .ai import web as aiweb

STATIC_DIR = Path(__file__).resolve().parent / "static"
# Only these are served, so a request path can never escape STATIC_DIR.
ASSETS = {
    "/": "index.html",
    "/index.html": "index.html",
    "/app.js": "app.js",
    "/apps.js": "apps.js",               # the Apps screen
    "/develop.js": "develop.js",         # the Develop screen, Settings > AI services
    "/codeedit.js": "codeedit.js",       # its highlighter and go-to-definition
    "/diag.js": "diag.js",               # the Diagnostics screen
    "/diagfleet.js": "diagfleet.js",     # its Fleet mode
    "/style.css": "style.css",
    "/inkapps.html": "inkapps.html",     # InkServices + InkLayout development page
}


class Handler(BaseHTTPRequestHandler):
    server_version = "ShelfKit-Server"
    protocol_version = "HTTP/1.1"
    app: App = None  # set by serve()

    # ── plumbing ───────────────────────────────────────────────────────────
    def log_message(self, fmt: str, *args) -> None:  # noqa: A003 - base class name
        """Silence the access log: the UI polls several times a second."""

    def _send(self, status: int, body: bytes, content_type: str, cache: str = "no-store") -> None:
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        # The UI is local and always freshly loaded; no-store keeps a stale page
        # from talking to a newer API after a restart. Preview PNGs opt out: they
        # are addressed by a hash of their inputs.
        self.send_header("Cache-Control", cache)
        self.end_headers()
        self.wfile.write(body)

    def _json(self, payload: dict, status: int = HTTPStatus.OK) -> None:
        self._send(status, json.dumps(payload).encode("utf-8"), "application/json")

    def _error(self, message: str, status: int = HTTPStatus.BAD_REQUEST) -> None:
        self._json({"error": message}, status)

    def _is_local_admin(self) -> bool:
        """Loopback peer, not proxied, and Host header points to loopback (blocks DNS rebinding)."""
        if self.client_address[0] not in ("127.0.0.1", "::1"):
            return False
        if self.headers.get("X-Forwarded-For") or self.headers.get("Forwarded"):
            return False
        host = (self.headers.get("Host") or "").strip().lower()
        if host:
            if host.startswith("["):
                hostname = host.partition("]")[0] + "]"
            else:
                hostname = host.partition(":")[0]
            if hostname not in ("127.0.0.1", "localhost", "[::1]"):
                return False
        return True

    def _body(self) -> dict:
        try:
            length = int(self.headers.get("Content-Length") or 0)
        except ValueError:
            return {}
        if length <= 0:
            return {}
        raw = self.rfile.read(length)
        if not raw:
            return {}
        try:
            parsed = json.loads(raw)
        except (ValueError, UnicodeDecodeError):
            return {}
        return parsed if isinstance(parsed, dict) else {}

    # ── routes ─────────────────────────────────────────────────────────────
    def do_GET(self) -> None:  # noqa: N802 - base class name
        url = urlparse(self.path)
        path = unquote(url.path)
        query = parse_qs(url.query)

        if inkphone.handle_get(self, path, url.query):   # /tag/<ID>: what an NFC tap opens
            return None
        if path in ASSETS:
            return self._serve_asset(ASSETS[path])
        if inkweb.handle_get(self, path, query):      # /api/inkapps*, /api/layout/*
            return None
        if inkdev.handle_get(self, path, query) or aiweb.handle_get(self, path, query):
            return None   # /api/dev/* (Develop screen), /api/ai (Settings › AI services)
        if path == "/api/state":
            return self._json(self.app.state())
        if path == "/api/hub-display":
            return self._json(self.app.hubdisp.info())
        if path == "/api/gpio":
            return self._json(self.app.gpio.info())
        if path == "/api/flash":
            from . import flasher
            from .app import REPO_ROOT
            return self._json({"flash": self.app.flash.info(full=True),
                               "files": flasher.hex_files(REPO_ROOT / "Release")})
        if path == "/api/voltage":
            import time as _time
            try:
                until = float((query.get("until") or [_time.time()])[0])
                since = float((query.get("since") or [until - 86400.0 * 7])[0])
            except ValueError:
                return self._error("since and until are unix times")
            tag = (query.get("tag") or [""])[0].strip().upper()
            if not tag or len(tag) > 4 or any(c not in "0123456789ABCDEF" for c in tag):
                return self._error("tag is a hex id such as 0100")
            return self._json(self.app.voltage_history(tag, since, until))
        if path in ("/api/diag/fleet", "/api/diag/band"):
            import time as _time
            try:
                until = float((query.get("until") or [_time.time()])[0])
                since = float((query.get("since") or [until - 86400.0 * 7])[0])
            except ValueError:
                return self._error("since and until are unix times")
            if until <= since:
                return self._error("until comes after since")
            if path == "/api/diag/fleet":
                only = [t.strip().upper() for t in (query.get("tags") or [""])[0].split(",")
                        if t.strip()]
                if any(len(t) > 4 or any(c not in "0123456789ABCDEF" for c in t) for t in only):
                    return self._error("tags is a comma list of hex ids such as 0100,0101")
                return self._json(self.app.diag_fleet(since, until, only or None))
            exclude = (query.get("exclude") or [""])[0].strip().upper() or None
            return self._json(self.app.diag_band(since, until, exclude))
        if path == "/api/diag/tag":
            tag = (query.get("tag") or [""])[0].strip().upper()
            if not tag or len(tag) > 4 or any(c not in "0123456789ABCDEF" for c in tag):
                return self._error("tag is a hex id such as 0100")
            return self._json(self.app.diag_tag(tag))
        if path == "/api/events":
            tag = (query.get("tag") or [""])[0].strip().upper()
            if not tag or len(tag) > 4 or any(c not in "0123456789ABCDEF" for c in tag):
                return self._error("tag is a hex id such as 0100")
            try:
                limit = int((query.get("limit") or ["2000"])[0])
            except ValueError:
                return self._error("limit is a number")
            return self._json(self.app.tag_events(tag, limit))
        if path == "/api/fw-history":
            tag = (query.get("tag") or [""])[0].strip().upper()
            if not tag or len(tag) > 4 or any(c not in "0123456789ABCDEF" for c in tag):
                return self._error("tag is a hex id such as 0100")
            return self._json(self.app.fw_history(tag))
        if path == "/api/power-runs":
            run = (query.get("id") or [""])[0]
            if run:
                try:
                    found = self.app.power_run(int(run))
                except ValueError:
                    return self._error("id is a number")
                if found is None:
                    return self._error(f"no archived measurement {run}", HTTPStatus.NOT_FOUND)
                return self._json(found)
            tag = (query.get("tag") or [""])[0].strip().upper()
            if not tag or len(tag) > 4 or any(c not in "0123456789ABCDEF" for c in tag):
                return self._error("tag is a hex id such as 0100")
            return self._json(self.app.power_runs(tag))
        if path == "/api/aliases.csv":
            return self._send(HTTPStatus.OK, self.app.aliases_csv().encode("utf-8"),
                              "text/csv; charset=utf-8")
        if path == "/api/poll":
            cursors = parse_cursors((query.get("c") or [""])[0])
            try:
                event_cursor = int((query.get("e") or ["0"])[0])
            except ValueError:
                event_cursor = 0
            return self._json(self.app.poll(cursors, event_cursor))
        if path == "/api/preview.png":
            return self._serve_preview(
                (query.get("t") or [""])[0], (query.get("kind") or ["device"])[0]
            )
        if path in ("/api/dump.bin", "/api/dump.txt"):
            kind = "bin" if path.endswith(".bin") else "txt"
            file = self.app.dump_file(kind)
            if file is None or not file.is_file():
                return self._error("no read-back yet", HTTPStatus.NOT_FOUND)
            body = file.read_bytes()
            if kind == "bin":
                content_type = "application/octet-stream"
            else:
                content_type = "text/plain; charset=utf-8"
            self._send(HTTPStatus.OK, body, content_type, cache="no-store")
            return
        if path == "/api/log":
            pane_f = (query.get("pane") or [""])[0].strip() or None
            grep = (query.get("grep") or [""])[0] or None
            use_regex = (query.get("re") or [""])[0].strip().lower() in ("1", "true", "yes")
            tail_raw = (query.get("tail") or [""])[0].strip()
            tail = None
            if tail_raw:
                try:
                    tail = int(tail_raw)
                except ValueError:
                    return self._error("tail is a positive integer")
                if tail <= 0:
                    return self._error("tail is a positive integer")
            after_raw = (query.get("after") or [""])[0].strip()
            after = None
            if after_raw:
                try:
                    after = int(after_raw)
                except ValueError:
                    return self._error("after is an integer arrival counter")
            fmt = (query.get("format") or [""])[0].strip().lower()
            try:
                if fmt == "json":
                    return self._json(self.app.log_rows(
                        pane_filter=pane_f, grep=grep, tail=tail,
                        use_regex=use_regex, after=after,
                    ))
                text = self.app.combined_log(
                    pane_filter=pane_f, grep=grep, tail=tail,
                    use_regex=use_regex, after=after,
                )
            except ValueError as exc:
                return self._error(str(exc))
            return self._send(
                HTTPStatus.OK,
                text.encode("utf-8", "replace"),
                "text/plain; charset=utf-8",
            )
        if path == "/api/admin/status":
            if not self._is_local_admin():
                return self._error("admin endpoints are localhost-only", HTTPStatus.FORBIDDEN)
            return self._json(self.app.admin_status())
        return self._error(f"no such path {path}", HTTPStatus.NOT_FOUND)

    def do_POST(self) -> None:  # noqa: N802 - base class name
        path = unquote(urlparse(self.path).path)
        if inkphone.handle_post(self, path):   # tag page forms: urlencoded, own origin check
            return None
        # A page on another site can POST here too (a plain form needs no permission), and
        # this server drives serial ports and runs the flasher. Browsers always say which
        # site a POST came from, so refuse one that is not this page.
        origin = self.headers.get("Origin")
        if origin and urlparse(origin).netloc != self.headers.get("Host"):
            return self._error("cross-site request refused", HTTPStatus.FORBIDDEN)
        body = self._body()
        if inkweb.handle_post(self, path, body):      # /api/inkapps*, /api/layout/*
            return None
        if inkdev.handle_post(self, path, body) or aiweb.handle_post(self, path, body):
            return None
        parts = [part for part in path.split("/") if part]
        # every endpoint is /api/<something>
        if not parts or parts[0] != "api":
            return self._error(f"no such path {path}", HTTPStatus.NOT_FOUND)

        try:
            if parts == ["api", "admin", "restart"]:
                if not self._is_local_admin():
                    return self._error("admin endpoints are localhost-only", HTTPStatus.FORBIDDEN)
                _ok, status, payload = self.app.request_restart(force=bool(body.get("force")))
                return self._json(payload, status)
            if parts == ["api", "flash"]:
                result = self.app.flash.start(
                    str(body.get("method") or ""), str(body.get("path") or ""),
                    body.get("pane"), bool(body.get("allow_partial")), body.get("port"))
                status = HTTPStatus.OK if result["ok"] else HTTPStatus.CONFLICT
                return self._json({**result, "state": self.app.state()}, status)
            if parts == ["api", "flash", "cancel"]:
                return self._json({**self.app.flash.cancel(), "state": self.app.state()})
            if parts == ["api", "prefs"]:
                result = self.app.set_prefs(body)
                status = HTTPStatus.OK if result["ok"] else HTTPStatus.BAD_REQUEST
                return self._json({**result, "state": self.app.state()}, status)
            if parts == ["api", "power-runs"]:
                # {"tag": "0100", "reason": "battery"|"firmware"|"other", "note": "..."}
                tag = str(body.get("tag") or "").strip().upper()
                if not tag or len(tag) > 4 or any(c not in "0123456789ABCDEF" for c in tag):
                    return self._error("tag is a hex id such as 0100")
                result = self.app.archive_power(tag, str(body.get("reason") or ""),
                                                str(body.get("note") or ""))
                return self._json(result, HTTPStatus.OK if result["ok"] else HTTPStatus.BAD_REQUEST)
            if parts == ["api", "power-runs", "delete"]:
                try:
                    run_id = int(body.get("id"))
                except (TypeError, ValueError):
                    return self._error("id is a number")
                result = self.app.delete_power_run(run_id)
                return self._json(result, HTTPStatus.OK if result["ok"] else HTTPStatus.NOT_FOUND)
            if parts == ["api", "aliases"]:
                result = self.app.import_aliases(str(body.get("csv") or ""))
                return self._json({"result": result, "state": self.app.state()})
            if parts == ["api", "hub-display"]:
                # {"enabled": true, "timeout_s": 300, "min_interval_s": 60, "title": "...",
                #  "show_alias": true, "stats": true, "stats_interval_s": 1800, "rotate": 90,
                #  "refresh": true (redraw now)}
                self.app.hubdisp.configure(refresh=bool(body.get("refresh")), **{
                    k: v for k, v in body.items() if k != "refresh"})
                return self._json(self.app.hubdisp.info())
            if parts == ["api", "gpio"]:
                # {"chip": "", "panes": {"hub": {"reset": "17", "boot": "27:high"}}}
                return self._json(self.app.gpio.configure(body))
            if parts == ["api", "cancel"]:
                self.app.cancel()
                return self._json(self.app.state())
            if parts == ["api", "queue", "cancel"]:
                if body.get("id") is not None:
                    try:
                        result = self.app.cancel_job(int(body["id"]))
                    except (TypeError, ValueError):
                        return self._error("id is a number")
                else:
                    result = self.app.cancel_queue()
                return self._json({"result": result, "state": self.app.state()})
            if parts == ["api", "tags", "forget"]:
                # batch: {"addrs": [...]} or {"not_seen_for": 600}
                result = self.app.forget_tags(
                    body.get("addrs") or [], body.get("not_seen_for"))
                return self._json({"result": result, "state": self.app.state()})
            if parts == ["api", "tags", "layout"]:
                # the shelf wall's drag and drop: {"tags": [{"hex", "grid_row", "grid_col"}],
                # "shelf_names": {...} (optional)}
                result = self.app.set_layout(body.get("tags"), body.get("shelf_names"))
                status = HTTPStatus.OK if result["ok"] else HTTPStatus.BAD_REQUEST
                return self._json({**result, "state": self.app.state()}, status)
            if len(parts) == 3 and parts[1] == "tags":
                # Tag metadata: alias, notes and the fleet-map position. The only
                # things on a tag the user types rather than the board reporting.
                updated = self.app.set_tag(parts[2], **body)
                if updated is None:
                    return self._error(f"bad tag id {parts[2]}")
                return self._json({"tag": updated, "state": self.app.state()})
            if len(parts) == 4 and parts[1] == "tags" and parts[3] == "read":
                try:
                    addr = int(parts[2], 16)
                except ValueError:
                    return self._error(f"bad tag id {parts[2]}")
                try:
                    start = int(str(body.get("start") or "0"), 0)
                    length = int(str(body.get("length") or hex(0x3000)), 0)
                except ValueError:
                    return self._error("start/length must be numbers")
                result = self.app.enqueue("read", addr, "read flash",
                                          start=start, length=length)
                return self._json({"result": result, "state": self.app.state()})
            if len(parts) == 4 and parts[1] == "tags" and parts[3] == "service":
                try:
                    addr = int(parts[2], 16)
                except ValueError:
                    return self._error(f"bad tag id {parts[2]}")
                result = self.app.enqueue("service", addr, "service label",
                                          note=body.get("note"), alias=body.get("alias"))
                return self._json({"result": result, "state": self.app.state()})
            if len(parts) == 4 and parts[1] == "tags" and parts[3] == "wipe":
                try:
                    addr = int(parts[2], 16)
                except ValueError:
                    return self._error(f"bad tag id {parts[2]}")
                result = self.app.enqueue("wipe", addr, "factory reset")
                return self._json({"result": result, "state": self.app.state()})
            if len(parts) == 4 and parts[1] == "tags" and parts[3] == "interval":
                try:
                    addr = int(parts[2], 16)
                except ValueError:
                    return self._error(f"bad tag id {parts[2]}")
                result = self.app.queue_poll_interval(addr, body.get("seconds"))
                return self._json({"result": result, "state": self.app.state()})
            if len(parts) == 4 and parts[1] == "tags" and parts[3] == "radio":
                try:
                    addr = int(parts[2], 16)
                except ValueError:
                    return self._error(f"bad tag id {parts[2]}")
                result = self.app.queue_tag_radio(addr, body.get("profile"))
                return self._json({"result": result, "state": self.app.state()})
            if parts == ["api", "radio", "move"]:
                result = self.app.queue_radio_all(body.get("profile"))
                return self._json({"result": result, "state": self.app.state()})
            if len(parts) == 4 and parts[1] == "tags" and parts[3] == "rail":
                try:
                    addr = int(parts[2], 16)
                except ValueError:
                    return self._error(f"bad tag id {parts[2]}")
                result = self.app.queue_rail_mode(addr, body.get("mode"))
                return self._json({"result": result, "state": self.app.state()})
            if len(parts) == 4 and parts[1] == "tags" and parts[3] == "nfc":
                try:
                    addr = int(parts[2], 16)
                except ValueError:
                    return self._error(f"bad tag id {parts[2]}")
                result = self.app.queue_nfc_link(addr)
                return self._json({"result": result, "state": self.app.state()})
            if len(parts) == 4 and parts[1] == "tags" and parts[3] == "forget":
                try:
                    addr = int(parts[2], 16)
                except ValueError:
                    return self._error(f"bad tag id {parts[2]}")
                result = self.app.forget_tags([addr])
                return self._json({"result": result, "state": self.app.state()})
            if parts == ["api", "firmware", "multicast"]:
                result = self.app.mc_update(body.get("tags") or [], str(body.get("path") or ""))
                return self._json({"result": result, "state": self.app.state()})
            if parts == ["api", "firmware", "multicast", "cancel"]:
                return self._json({"result": self.app.mc_cancel(), "state": self.app.state()})
            if len(parts) == 4 and parts[1] == "tags" and parts[3] == "flash":
                try:
                    addr = int(parts[2], 16)
                except ValueError:
                    return self._error(f"bad tag id {parts[2]}")
                path = str(body.get("path") or "")
                from . import firmware
                stamp = firmware.file_info(Path(path)) if path else None
                label = (Path(path).name or "firmware") + (f" {stamp['text']}" if stamp else "")
                result = self.app.enqueue("firmware", addr, label, path=path)
                return self._json({"result": result, "state": self.app.state()})
            if len(parts) == 4 and parts[1] == "tags" and parts[3] == "assign":
                try:
                    addr = int(parts[2], 16)
                except ValueError:
                    return self._error(f"bad tag id {parts[2]}")
                wanted = str(body.get("id") or "")
                result = self.app.enqueue("id", addr, f"set id {wanted}", id=wanted)
                return self._json({"result": result, "state": self.app.state()})
            if path == "/api/hubs/add":
                return self._pane_result(self.app.add_hub(
                    body.get("port"), body.get("baud"), body.get("name")))
            if len(parts) == 4 and parts[1] == "pane":
                return self._pane_command(parts[2], parts[3], body)
        except Exception as exc:  # noqa: BLE001 - a bad request must not kill the server
            return self._error(f"{type(exc).__name__}: {exc}", HTTPStatus.INTERNAL_SERVER_ERROR)
        return self._error(f"no such path {path}", HTTPStatus.NOT_FOUND)

    def _pane_result(self, result: dict) -> None:
        self._json({**result, "state": self.app.state()},
                   HTTPStatus.OK if result["ok"] else HTTPStatus.CONFLICT)

    def _pane_command(self, key: str, action: str, body: dict) -> None:
        if key not in self.app.panes:
            if action == "add":
                return self._pane_result(self.app.add_hub(
                    body.get("port"), body.get("baud"), body.get("name"), key=key))
            return self._error(f"no pane {key}", HTTPStatus.NOT_FOUND)
        if action == "open":
            self.app.open_pane(key, body.get("port"), body.get("baud"))
        elif action == "close":
            self.app.close_pane(key)
        elif action in ("remove", "add", "port"):
            if action == "remove":
                result = self.app.remove_pane(key)
            elif action == "add":
                result = self.app.add_pane(key, body.get("port"), body.get("baud"))
            else:
                result = self.app.change_port(key, body.get("port"), body.get("baud"))
            return self._pane_result(result)
        elif action == "rename":
            return self._pane_result(self.app.rename_hub(key, str(body.get("label") or "")))
        elif action == "clear":
            self.app.clear_pane(key)
        elif action == "heartbeat":
            self.app.heartbeat(key, "asked from the page")
        elif action == "line":
            line = str(body.get("line") or "").lower()
            if line not in ("dtr", "rts"):
                return self._error("line must be dtr or rts")
            self.app.set_line(key, line, bool(body.get("value")))
        elif action == "toggle":
            line = str(body.get("line") or "").lower()
            if line not in ("dtr", "rts"):
                return self._error("line must be dtr or rts")
            self.app.toggle_line(key, line)
        elif action == "reset":
            self.app.pulse_reset(key)
        elif action == "send":
            result = self.app.send_raw(
                key, str(body.get("text") or ""), bool(body.get("hex")), str(body.get("eol") or "lf")
            )
            if not result.get("ok"):
                return self._error(result.get("error") or "not sent")
        else:
            return self._error(f"no action {action}", HTTPStatus.NOT_FOUND)
        return self._json(self.app.state())

    def _serve_preview(self, token: str, kind: str) -> None:
        """A preview PNG: kind=original (colour) or kind=device (1:1 BWR).

        Served from the render cache first, then from the store - a stored frame
        keeps working across a restart, which is what makes Fleet thumbnails
        permanent.
        """
        body = self.app.bitmap_png(token, "original" if kind == "original" else "device")
        if body is None:
            return self._error("that preview has expired - render it again", HTTPStatus.NOT_FOUND)
        # The token is a hash of the render inputs, so this document never changes.
        self._send(HTTPStatus.OK, body, "image/png", cache="max-age=3600, immutable")

    def _serve_asset(self, name: str) -> None:
        path = STATIC_DIR / name
        try:
            body = path.read_bytes()
        except OSError as exc:
            return self._error(f"cannot read {name}: {exc}", HTTPStatus.INTERNAL_SERVER_ERROR)
        content_type = mimetypes.guess_type(name)[0] or "application/octet-stream"
        if content_type.startswith("text/") or content_type == "application/javascript":
            content_type += "; charset=utf-8"
        self._send(HTTPStatus.OK, body, content_type)


def parse_cursors(value: str) -> dict[str, str]:
    """Parse the poll query: "hub=1:12,tag=0:3" -> {"hub": "1:12", "tag": "0:3"}.

    The separator between the pane name and its cursor is "=", and the cursor
    itself is "epoch:seq". Splitting on ":" first - which is what a "hub:1:12"
    form would suggest - silently turns the key into "hub=1", the lookup misses,
    and every poll then returns the whole buffer again. That is the bug that made
    the console look like it was re-printing: keep the "=" split first.
    A "hub:1:12" form is also accepted for older callers.
    """
    cursors: dict[str, str] = {}
    for part in value.split(","):
        part = part.strip()
        if not part:
            continue
        key, sep, cursor = part.partition("=")
        if not sep:                      # legacy "hub:1:12"
            key, _, cursor = part.partition(":")
        epoch, _, seq = cursor.partition(":")
        if key:
            cursors[key] = f"{epoch}:{seq}"
    return cursors


def lan_address() -> str:
    """This machine's address on the local network.

    Connecting a UDP socket sends nothing; it only makes the OS pick the interface
    it would route through. 192.0.2.1 is a documentation address (RFC 5737)."""
    import socket
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.connect(("192.0.2.1", 9))
            return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"


class QuietServer(ThreadingHTTPServer):
    """A browser or proxy that drops a keep-alive connection (reload, closed tab, a
    phone going to sleep) is normal: don't print a traceback for it."""

    def handle_error(self, request, client_address):
        if isinstance(sys.exc_info()[1], (ConnectionResetError, ConnectionAbortedError, BrokenPipeError)):
            return
        super().handle_error(request, client_address)


def make_server(app: App, host: str = "127.0.0.1", port: int = 8765) -> ThreadingHTTPServer:
    handler = type("ShelfKitHandler", (Handler,), {"app": app})
    server = QuietServer((host, port), handler)
    server.daemon_threads = True
    # where the tag pages are, unless Settings names the address phones use (a proxy)
    bound, real_port = server.server_address[:2]
    shown = lan_address() if bound in ("0.0.0.0", "::", "") else bound
    app.server_base = f"http://{shown}:{real_port}"
    return server


def serve(app: App, host: str = "127.0.0.1", port: int = 8765) -> ThreadingHTTPServer:
    """Start serving in a background thread; returns the running server."""
    server = make_server(app, host, port)
    threading.Thread(target=server.serve_forever, name="http", daemon=True).start()
    return server
