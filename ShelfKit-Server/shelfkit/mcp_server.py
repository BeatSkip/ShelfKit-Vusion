#!/usr/bin/env python3
"""Stdio MCP server for ShelfKit debugging, telemetry, control, and restarts.

Pure Python standard-library JSON-RPC 2.0 server over stdin/stdout (newline-
delimited UTF-8 JSON per the MCP stdio transport). Bridges to a running ShelfKit
server's local HTTP API (default http://127.0.0.1:8765, override with
SHELFKIT_URL) so restarting ShelfKit never drops the MCP connection.

Run:
    python ShelfKit-Server/shelfkit/mcp_server.py
"""

from __future__ import annotations

import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any

SERVER_DIR = Path(__file__).resolve().parent.parent
REPO_ROOT = SERVER_DIR.parent
if str(SERVER_DIR) not in sys.path:
    sys.path.insert(0, str(SERVER_DIR))

from shelfkit import flasher, supervisor  # noqa: E402

SUPPORTED_PROTOCOLS = ("2025-06-18", "2025-03-26", "2024-11-05")
DEFAULT_URL = "http://127.0.0.1:8765"

# Sent to the agent when it connects, so it knows the basics without reading the repo.
INSTRUCTIONS = """\
ShelfKit drives e-paper shelf tags over radio hubs attached to this PC. Start with shelfkit_status.
Tags are named by a 4-digit hex id (B0CD). Tag models: Europa (2.6", hub Galileo, 868 MHz) and
Ganymede (7.4", hub Juno, 2.4 GHz). Hubble is a power meter.
A queued change reaches a tag at its next check-in, which can take minutes, and every picture costs
battery. Firmware updates and pushes touch real hardware: do them only when the user asks.
In the ShelfKit repository, AGENTS.md has the boards, the rules and where everything is, and
Documentation/fleet/<name>.md has one page per board."""


def _base_url() -> str:
    return (os.environ.get("SHELFKIT_URL") or DEFAULT_URL).rstrip("/")


def _clean_tag(tag: Any) -> str:
    s = str(tag or "").strip().upper()
    if s.startswith("0X"):
        s = s[2:]
    if not s or len(s) > 4 or any(c not in "0123456789ABCDEF" for c in s):
        raise ValueError(f"bad tag hex id {tag!r} (expected 1-4 hex digits, e.g. '3DEA')")
    return s.zfill(4)


def _check_axsem_hex(path: str, allowed_kinds: tuple[str, ...], purpose: str,
                     allow_ganymede: bool = False) -> str:
    name = Path(path).name
    if not name.lower().endswith(".hex"):
        raise ValueError(f"{purpose} requires a .hex file, got {name!r}")
    is_ganymede = allow_ganymede and name.lower().startswith("shelfkit-ganymede")
    if not flasher.axsem_image(name) and not is_ganymede:
        raise ValueError(f"refusing {purpose} of non-Axsem image {name!r}")
    kind = flasher.hex_kind(name)
    if kind not in allowed_kinds:
        raise ValueError(
            f"refusing {purpose} of {kind!r} image {name!r} "
            f"(allowed kinds: {', '.join(allowed_kinds)})"
        )
    return kind


def _http(method: str, path: str, body: dict | None = None,
          timeout: float = 10.0) -> tuple[int, Any]:
    url = f"{_base_url()}{path}"
    data = None
    headers = {"Accept": "application/json, text/plain"}
    if body is not None:
        data = json.dumps(body).encode("utf-8")
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            raw = resp.read().decode("utf-8", "replace")
            ct = resp.headers.get("Content-Type", "")
            if "json" in ct:
                return resp.status, json.loads(raw)
            return resp.status, raw
    except urllib.error.HTTPError as exc:
        raw = exc.read().decode("utf-8", "replace")
        try:
            parsed = json.loads(raw)
        except ValueError:
            parsed = {"error": raw or str(exc)}
        return exc.code, parsed
    except urllib.error.URLError as exc:
        raise ConnectionError(f"cannot reach ShelfKit server at {_base_url()}: {exc.reason}") from exc


def _resolve_hub_pane(state: dict, requested: str | None) -> str:
    panes = state.get("panes") or []
    if requested:
        want = requested.strip().lower()
        for p in panes:
            if want in (str(p.get("key", "")).lower(), str(p.get("name", "")).lower(),
                        str(p.get("label") or "").lower()):
                return str(p["key"])
        raise ValueError(f"unknown pane {requested!r}; available: {[p.get('key') for p in panes]}")
    hub_key = state.get("hub")
    if hub_key:
        return str(hub_key)
    if panes:
        return str(panes[0]["key"])
    raise ValueError("no serial panes configured")


def _hubs_summary(state: dict) -> list[dict]:
    """Every hub pane on one line each: which hub it is, its radio, port, health and flags."""
    out = []
    for hub in state.get("hubs") or []:
        caps = hub.get("caps") or {}
        air = hub.get("airtime") or {}
        out.append({
            "pane": hub.get("key"),
            "name": hub.get("name"),
            "label": hub.get("label"),
            "hub": hub.get("title"),
            "radio": hub.get("radio_text"),
            "port": hub.get("port"),
            "status": hub.get("status"),
            "primary": hub.get("key") == state.get("hub"),
            "heartbeat": (hub.get("heartbeat") or {}).get("state"),
            "tags": hub.get("tags"),
            "features": sorted(name for name, value in caps.items() if value is True),
            "fastbaud": caps.get("fastbaud"),
            "banner": caps.get("banner"),
            "airtime_percent": air.get("percent"),
            "prearmed": air.get("armed"),
        })
    return out


def _active_tags_summary(state: dict, active_within_s: float | None = None) -> list[dict]:
    tag_info = state.get("tag_info") or {}
    rows: list[dict] = []
    for dec_key, info in tag_info.items():
        try:
            hex_id = f"{int(dec_key):04X}"
        except (TypeError, ValueError):
            hex_id = str(dec_key)
        seen = info.get("seen")
        if active_within_s is not None and (seen is None or seen > active_within_s):
            continue
        vdd = info.get("vdd") or {}
        load = vdd.get("load") or {}
        fw = info.get("fw") or {}
        fw_str = (
            f"{fw['version']}-{fw['build']}"
            if fw.get("version") and fw.get("build") is not None
            else fw.get("version")
        )
        rows.append({
            "hex_id": hex_id,
            "alias": info.get("alias"),
            "notes": info.get("notes"),
            "board": info.get("board_name"),
            "hub_pane": info.get("hub"),
            "seen_age_s": seen,
            "fw": fw_str,
            "rail_off": info.get("rail_off"),
            "radio": info.get("radio"),
            "poll_s": info.get("poll_s") or info.get("poll_default_s"),
            "vdd_v": vdd.get("volts"),
            "vdd_last_v": vdd.get("last"),
            "battery_pct": vdd.get("percent"),
            "settling": vdd.get("settling"),
            "sag_mv": round(load["sag_v"] * 1000) if load.get("sag_v") is not None else None,
            "r_ohm": load.get("r_ohm"),
            "temp_c": load.get("temp_c"),
            "esag_mv": round(load["epd_sag_v"] * 1000) if load.get("epd_sag_v") is not None else None,
            "avg_ua": fw.get("avg_ua"),
            "life_days": fw.get("life_days"),
            "uptime_s": fw.get("uptime_s"),
        })
    rows.sort(key=lambda r: (r["seen_age_s"] is None, r["seen_age_s"] or 1e12))
    return rows


# ── tool implementations ────────────────────────────────────────────────────

def tool_status(args: dict) -> dict:
    active_hours = args.get("active_within_hours", 24)
    active_within_s = float(active_hours) * 3600.0 if active_hours else None
    _, state = _http("GET", "/api/state")
    admin = None
    try:
        st_code, st_body = _http("GET", "/api/admin/status")
        if st_code == 200 and isinstance(st_body, dict):
            admin = st_body
    except ConnectionError:
        pass
    return {
        "url": _base_url(),
        "admin": admin,
        "panes": state.get("panes"),
        "hub": state.get("hub"),
        "hubs": _hubs_summary(state),
        "hub_caps": state.get("hub_caps"),
        "sending": state.get("sending"),
        "send_to": state.get("send_to"),
        "queue": state.get("queue"),
        "airtime": state.get("airtime"),
        "flash": state.get("flash"),
        "tags": _active_tags_summary(state, active_within_s=active_within_s),
    }


def tool_hub_log(args: dict) -> dict:
    tail = int(args.get("tail", 100))
    if tail <= 0:
        tail = 100
    params: dict[str, str] = {"format": "json", "tail": str(tail)}
    if args.get("pane"):
        params["pane"] = str(args["pane"])
    if args.get("grep"):
        params["grep"] = str(args["grep"])
    if bool(args.get("regex", False)):
        params["re"] = "1"
    if args.get("after") is not None:
        params["after"] = str(int(args["after"]))
    qs = urllib.parse.urlencode(params)
    code, body = _http("GET", f"/api/log?{qs}")
    if code != 200:
        return {"ok": False, "status": code, "error": body}
    return body


def tool_tag_detail(args: dict) -> dict:
    hex_id = _clean_tag(args.get("tag"))
    hours = float(args.get("hours", 24))
    event_limit = int(args.get("event_limit", 50))
    now = time.time()
    since = now - hours * 3600.0

    _, state = _http("GET", "/api/state")
    dec_key = str(int(hex_id, 16))
    live = (state.get("tag_info") or {}).get(dec_key)

    _, volt = _http("GET", f"/api/voltage?tag={hex_id}&since={since:.0f}&until={now:.0f}")
    _, events = _http("GET", f"/api/events?tag={hex_id}&limit={event_limit}")
    _, diag = _http("GET", f"/api/diag/tag?tag={hex_id}")
    _, fw_hist = _http("GET", f"/api/fw-history?tag={hex_id}")
    _, runs = _http("GET", f"/api/power-runs?tag={hex_id}")

    volt_out = dict(volt) if isinstance(volt, dict) else volt
    if isinstance(volt_out, dict) and isinstance(volt_out.get("points"), list):
        pts = volt_out["points"]
        volt_out["point_count"] = len(pts)
        volt_out["recent_points"] = pts[-30:]
        del volt_out["points"]

    return {
        "hex_id": hex_id,
        "live": live,
        "voltage": volt_out,
        "diag": diag,
        "fw_history": fw_hist,
        "power_runs": runs,
        "recent_events": events.get("events", events)[-event_limit:] if isinstance(events, dict) else events,
    }


def tool_fleet_power(args: dict) -> dict:
    hours = float(args.get("hours", 24))
    now = time.time()
    since = now - hours * 3600.0
    params = {"since": f"{since:.0f}", "until": f"{now:.0f}"}
    if args.get("tags"):
        tags = [_clean_tag(t) for t in args["tags"]]
        params["tags"] = ",".join(tags)
    qs = urllib.parse.urlencode(params)
    code, body = _http("GET", f"/api/diag/fleet?{qs}")
    if code != 200:
        return {"ok": False, "status": code, "error": body}
    return body


def tool_list_firmware(_args: dict) -> dict:
    code, body = _http("GET", "/api/flash")
    if code != 200:
        return {"ok": False, "status": code, "error": body}
    return body


def _log_cursor(pane: str | None) -> int:
    params = {"format": "json", "tail": "1"}
    if pane:
        params["pane"] = pane
    code, body = _http("GET", f"/api/log?{urllib.parse.urlencode(params)}")
    if code == 200 and isinstance(body, dict):
        return int(body.get("last_arrival") or 0)
    return 0


def _log_after(pane: str | None, after: int) -> list[str]:
    params = {"format": "json", "after": str(after)}
    if pane:
        params["pane"] = pane
    code, body = _http("GET", f"/api/log?{urllib.parse.urlencode(params)}")
    if code == 200 and isinstance(body, dict):
        return list(body.get("lines") or [])
    return []


def tool_hub_ping(args: dict) -> dict:
    _, state = _http("GET", "/api/state")
    pane = _resolve_hub_pane(state, args.get("pane"))
    wait_s = min(max(float(args.get("wait_s", 0.6)), 0.1), 5.0)
    cursor = _log_cursor(pane)
    code, body = _http("POST", f"/api/pane/{pane}/heartbeat", {})
    if code != 200:
        return {"ok": False, "status": code, "error": body}
    time.sleep(wait_s)
    return {
        "ok": True,
        "pane": pane,
        "new_lines": _log_after(pane, cursor),
    }


def tool_hub_send(args: dict) -> dict:
    text = str(args.get("text") or "")
    if not text:
        raise ValueError("text is required")
    _, state = _http("GET", "/api/state")
    pane = _resolve_hub_pane(state, args.get("pane"))
    wait_s = min(max(float(args.get("wait_s", 0.5)), 0.05), 5.0)
    cursor = _log_cursor(pane)
    payload = {
        "text": text,
        "hex": bool(args.get("hex", False)),
        "eol": str(args.get("eol") or "lf"),
    }
    code, body = _http("POST", f"/api/pane/{pane}/send", payload)
    if code != 200:
        return {"ok": False, "status": code, "error": body}
    time.sleep(wait_s)
    return {
        "ok": True,
        "pane": pane,
        "sent": text,
        "new_lines": _log_after(pane, cursor),
    }


def tool_tag_action(args: dict) -> dict:
    action = str(args.get("action") or "").strip().lower()
    if action == "cancel_queue":
        if args.get("job_id") is not None:
            body: dict[str, Any] = {"id": int(args["job_id"])}
        elif bool(args.get("all", False)):
            body = {}
        else:
            raise ValueError("cancel_queue requires job_id, or explicit all=true to cancel every job")
        code, resp = _http("POST", "/api/queue/cancel", body)
        return {"ok": code == 200, "status": code, "result": resp.get("result") if isinstance(resp, dict) else resp}

    hex_id = _clean_tag(args.get("tag"))
    if action == "service":
        body = {}
        if args.get("note") is not None:
            body["note"] = str(args["note"])
        if args.get("alias") is not None:
            body["alias"] = str(args["alias"])
        code, resp = _http("POST", f"/api/tags/{hex_id}/service", body)
    elif action == "rail":
        mode = str(args.get("mode") or "").strip().lower()
        if mode not in ("hold", "off"):
            raise ValueError("mode must be 'hold' or 'off'")
        code, resp = _http("POST", f"/api/tags/{hex_id}/rail", {"mode": mode})
    elif action == "interval":
        seconds = int(args["seconds"])
        code, resp = _http("POST", f"/api/tags/{hex_id}/interval", {"seconds": seconds})
    elif action == "radio":
        profile = int(args["profile"])
        code, resp = _http("POST", f"/api/tags/{hex_id}/radio", {"profile": profile})
    elif action == "ota":
        path = str(args.get("path") or "").strip()
        if not path:
            raise ValueError("path is required for action='ota' (e.g. 'Release/shelfkit-europa-latest.hex')")
        _check_axsem_hex(path, ("app",), "OTA firmware update", allow_ganymede=True)
        code, resp = _http("POST", f"/api/tags/{hex_id}/flash", {"path": path})
    elif action == "nfc":
        code, resp = _http("POST", f"/api/tags/{hex_id}/nfc", {})
    elif action == "archive_power":
        reason = str(args.get("reason") or "other").strip().lower()
        note = str(args.get("note") or "")
        code, resp = _http("POST", "/api/power-runs", {"tag": hex_id, "reason": reason, "note": note})
    else:
        raise ValueError(
            f"unknown action {action!r}; choose from: service, rail, interval, radio, ota, nfc, archive_power, cancel_queue"
        )
    out = resp.get("result", resp) if isinstance(resp, dict) else resp
    return {"ok": code == 200, "status": code, "tag": hex_id, "action": action, "result": out}


def tool_flash_serial(args: dict) -> dict:
    path = str(args.get("path") or "").strip()
    if not path:
        raise ValueError("path is required (e.g. 'Release/shelfkit-galileo-latest.hex')")
    # Serial bootloader only: allow app or hub images; never full/bootloader/non-Axsem images
    # and never expose debugger --eraseall through MCP.
    kind = _check_axsem_hex(path, ("app", "hub"), "serial bootloader flash")
    payload: dict[str, Any] = {
        "method": "serial",
        "path": path,
        "allow_partial": False,
    }
    if args.get("port"):
        payload["port"] = str(args["port"])
    if args.get("pane"):
        payload["pane"] = str(args["pane"])

    code, resp = _http("POST", "/api/flash", payload)
    if code != 200 or not (isinstance(resp, dict) and resp.get("ok")):
        return {"ok": False, "status": code, "kind": kind, "response": resp}

    if not bool(args.get("wait", True)):
        return {"ok": True, "started": True, "kind": kind, "flash": resp.get("flash")}

    timeout_s = min(max(float(args.get("timeout_s", 60.0)), 5.0), 180.0)
    deadline = time.monotonic() + timeout_s
    last_info: dict = {}
    while time.monotonic() < deadline:
        time.sleep(0.5)
        fcode, fbody = _http("GET", "/api/flash")
        if fcode == 200 and isinstance(fbody, dict):
            last_info = fbody.get("flash") or {}
            if not last_info.get("active"):
                return {"ok": bool(last_info.get("ok")), "kind": kind, "flash": last_info}
    return {"ok": False, "error": f"flash still running after {timeout_s:.0f}s", "flash": last_info}


def tool_restart_server(args: dict) -> dict:
    # 1. Pre-flight syntax check so a broken edit never kills the running server.
    if not bool(args.get("skip_syntax_check", False)):
        errors = supervisor.check_syntax(SERVER_DIR)
        if errors:
            return {
                "ok": False,
                "phase": "syntax_check",
                "error": "refusing to restart: Python syntax errors found",
                "errors": errors,
            }

    # 2. Check current server status and supervisor availability.
    try:
        st_code, before = _http("GET", "/api/admin/status", timeout=3.0)
    except ConnectionError as exc:
        last = supervisor.read_last_status(SERVER_DIR)
        return {"ok": False, "phase": "connect", "error": str(exc), "last_supervisor_status": last}

    if st_code == 404:
        return {
            "ok": False,
            "phase": "unsupported",
            "error": "running ShelfKit server predates /api/admin/restart; restart it manually once "
                     "so it runs under the new supervisor, then future restarts work automatically",
        }
    if st_code != 200 or not isinstance(before, dict):
        return {"ok": False, "phase": "status", "status": st_code, "error": before}
    if not before.get("supervised"):
        return {
            "ok": False,
            "phase": "unsupervised",
            "error": "running server is not under the restart supervisor (relaunch without --no-supervise)",
            "status": before,
        }

    old_pid = before.get("pid")
    old_started = before.get("started_at")
    req_at = time.time()

    # 3. Trigger clean restart.
    rcode, rbody = _http("POST", "/api/admin/restart", {"force": bool(args.get("force", False))}, timeout=5.0)
    if rcode != 200:
        return {"ok": False, "phase": "request", "status": rcode, "error": rbody}

    # 4. Wait for the new process (distinct pid or started_at) to come online.
    timeout_s = min(max(float(args.get("timeout_s", 20.0)), 3.0), 60.0)
    settle_s = min(max(float(args.get("settle_s", 1.5)), 0.0), 10.0)
    deadline = time.monotonic() + timeout_s
    after = None
    while time.monotonic() < deadline:
        time.sleep(0.3)
        try:
            acode, abody = _http("GET", "/api/admin/status", timeout=2.0)
        except ConnectionError:
            continue
        if acode == 200 and isinstance(abody, dict):
            if abody.get("pid") != old_pid or abody.get("started_at") != old_started:
                after = abody
                break

    if after is None:
        last = supervisor.read_last_status(SERVER_DIR)
        if last and (last.get("at") or 0) < req_at - 1.0:
            last = None
        return {
            "ok": False,
            "phase": "wait_boot",
            "old_pid": old_pid,
            "error": f"new server process did not answer within {timeout_s:.0f}s",
            "last_supervisor_status": last,
        }

    if settle_s > 0:
        time.sleep(settle_s)

    _, state = _http("GET", "/api/state", timeout=5.0)
    _, log = _http("GET", "/api/log?format=json&tail=25", timeout=5.0)
    return {
        "ok": True,
        "old_pid": old_pid,
        "new_pid": after.get("pid"),
        "uptime_s": after.get("uptime_s"),
        "panes": state.get("panes"),
        "hubs": _hubs_summary(state),
        "hub_caps": state.get("hub_caps"),
        "recent_log": log.get("lines") if isinstance(log, dict) else [],
    }


TOOLS: list[dict[str, Any]] = [
    {
        "name": "shelfkit_status",
        "description": "Live ShelfKit server status: process PID/supervisor state, open serial panes, every hub (fleet name, radio, port, health, features, tags served), queue, air-time budget, and active tags (voltage, sag, R_int, temp, avg_ua, fw, and the hub pane that last heard each).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "active_within_hours": {
                    "type": "number",
                    "description": "Only list tags seen within this many hours (default 24; 0 = all tags).",
                },
            },
        },
        "handler": tool_status,
    },
    {
        "name": "shelfkit_hub_log",
        "description": "Read recent serial log lines from the running ShelfKit server (optional pane, substring or regex filter, and arrival cursor).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "tail": {"type": "integer", "description": "Number of newest lines to return (default 100)."},
                "pane": {"type": "string", "description": "Optional pane key or name (e.g. 'hub' or 'a')."},
                "grep": {"type": "string", "description": "Optional case-insensitive substring filter (max 200 chars; set regex=true for regex)."},
                "regex": {"type": "boolean", "description": "Treat grep as a regex instead of a literal substring (default false)."},
                "after": {"type": "integer", "description": "Only return lines with arrival > after (use last_arrival from a previous call)."},
            },
        },
        "handler": tool_hub_log,
    },
    {
        "name": "shelfkit_tag_detail",
        "description": "Detailed telemetry for one tag: live state, voltage history & drain stats, recent events, jobs, firmware reports, and archived power runs.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "tag": {"type": "string", "description": "4-hex-digit tag ID, e.g. '3DEA'."},
                "hours": {"type": "number", "description": "Hours of voltage history (default 24)."},
                "event_limit": {"type": "integer", "description": "Max recent events (default 50)."},
            },
            "required": ["tag"],
        },
        "handler": tool_tag_detail,
    },
    {
        "name": "shelfkit_fleet_power",
        "description": "Fleet-wide power & check-in diagnostics (/api/diag/fleet): per-tag drain rates, missed check-ins, pushes, and per-firmware comparison.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "hours": {"type": "number", "description": "Lookback window in hours (default 24)."},
                "tags": {
                    "type": "array",
                    "items": {"type": "string"},
                    "description": "Optional subset of tag hex IDs.",
                },
            },
        },
        "handler": tool_fleet_power,
    },
    {
        "name": "shelfkit_list_firmware",
        "description": "List available .hex firmware builds in Release/ and current serial/debugger flash status.",
        "inputSchema": {"type": "object", "properties": {}},
        "handler": tool_list_firmware,
    },
    {
        "name": "shelfkit_hub_ping",
        "description": "Send a hub heartbeat (P/PONG) on a pane and return only the newly arrived hub log lines.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "pane": {"type": "string", "description": "Optional pane key/name (defaults to hub pane)."},
                "wait_s": {"type": "number", "description": "Seconds to wait for reply lines (default 0.6)."},
            },
        },
        "handler": tool_hub_ping,
    },
    {
        "name": "shelfkit_hub_send",
        "description": "Send a raw debug command line to a serial pane (e.g. 'P', 'V') and return only the newly arrived log lines.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "text": {"type": "string", "description": "Command text to send."},
                "pane": {"type": "string", "description": "Optional pane key/name (defaults to hub pane)."},
                "hex": {"type": "boolean", "description": "Interpret text as hex bytes (default false)."},
                "eol": {"type": "string", "enum": ["lf", "cr", "crlf", "none"], "description": "Line ending (default 'lf')."},
                "wait_s": {"type": "number", "description": "Seconds to wait for reply lines (default 0.5)."},
            },
            "required": ["text"],
        },
        "handler": tool_hub_send,
    },
    {
        "name": "shelfkit_tag_action",
        "description": "Queue a controlled action for a tag: service label, rail mode ('hold'|'off'), poll interval, radio profile, OTA app-only firmware update, NFC URL write, archive power run, or cancel queue.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "action": {
                    "type": "string",
                    "enum": ["service", "rail", "interval", "radio", "ota", "nfc", "archive_power", "cancel_queue"],
                },
                "tag": {"type": "string", "description": "4-hex-digit tag ID (required except for cancel_queue)."},
                "mode": {"type": "string", "enum": ["hold", "off"], "description": "For action='rail'."},
                "seconds": {"type": "integer", "description": "For action='interval'."},
                "profile": {"type": "integer", "description": "For action='radio' (0..6)."},
                "path": {"type": "string", "description": "For action='ota', app-only tag image e.g. 'Release/shelfkit-europa-latest.hex'."},
                "reason": {"type": "string", "enum": ["battery", "firmware", "other"], "description": "For action='archive_power'."},
                "note": {"type": "string", "description": "Optional note for action='service' or 'archive_power'."},
                "alias": {"type": "string", "description": "Optional alias override for action='service'."},
                "job_id": {"type": "integer", "description": "Job id for action='cancel_queue'."},
                "all": {"type": "boolean", "description": "Required as true to cancel ALL queued jobs when job_id is omitted."},
            },
            "required": ["action"],
        },
        "handler": tool_tag_action,
    },
    {
        "name": "shelfkit_flash_serial",
        "description": "Flash an Axsem app-only or hub .hex file over the serial bootloader (refuses full, bootloader, and non-Axsem images).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "Path to app-only or hub .hex (e.g. 'Release/shelfkit-galileo-latest.hex')."},
                "port": {"type": "string", "description": "Serial port (e.g. 'COM4')."},
                "pane": {"type": "string", "description": "Optional pane key/name instead of port."},
                "wait": {"type": "boolean", "description": "Wait for flashing to finish (default true)."},
                "timeout_s": {"type": "number", "description": "Max seconds to wait (default 60)."},
            },
            "required": ["path"],
        },
        "handler": tool_flash_serial,
    },
    {
        "name": "shelfkit_restart_server",
        "description": "Syntax-check ShelfKit-Server, trigger a clean supervised restart via POST /api/admin/restart, wait for the new process to come up, and return hub status + boot log.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "timeout_s": {"type": "number", "description": "Max seconds to wait for new process (default 20)."},
                "settle_s": {"type": "number", "description": "Extra seconds after boot for hub banner/baud negotiation (default 1.5)."},
                "force": {"type": "boolean", "description": "Allow restart even if a transfer/flash is active (default false)."},
                "skip_syntax_check": {"type": "boolean", "description": "Skip local pre-restart syntax check (server still checks before shutdown)."},
            },
        },
        "handler": tool_restart_server,
    },
]

TOOL_MAP = {t["name"]: t for t in TOOLS}


# ── JSON-RPC 2.0 stdio transport ────────────────────────────────────────────

def _send(msg: Any) -> None:
    sys.stdout.write(json.dumps(msg, separators=(",", ":"), ensure_ascii=False) + "\n")
    sys.stdout.flush()


def _error(req_id: Any, code: int, message: str) -> dict:
    return {"jsonrpc": "2.0", "id": req_id, "error": {"code": code, "message": message}}


def handle_message(msg: dict) -> dict | None:
    method = msg.get("method")
    req_id = msg.get("id")
    params = msg.get("params") or {}

    # Notifications have no "id" and must receive no response.
    if req_id is None:
        return None

    if method == "initialize":
        requested = params.get("protocolVersion")
        version = requested if requested in SUPPORTED_PROTOCOLS else SUPPORTED_PROTOCOLS[0]
        return {
            "jsonrpc": "2.0",
            "id": req_id,
            "result": {
                "protocolVersion": version,
                "capabilities": {"tools": {}},
                "serverInfo": {"name": "shelfkit", "version": "1.0.0"},
                "instructions": INSTRUCTIONS,
            },
        }

    if method == "ping":
        return {"jsonrpc": "2.0", "id": req_id, "result": {}}

    if method == "tools/list":
        specs = [
            {"name": t["name"], "description": t["description"], "inputSchema": t["inputSchema"]}
            for t in TOOLS
        ]
        return {"jsonrpc": "2.0", "id": req_id, "result": {"tools": specs}}

    if method == "tools/call":
        name = params.get("name")
        args = params.get("arguments") or {}
        tool = TOOL_MAP.get(name)
        if tool is None:
            return _error(req_id, -32602, f"unknown tool {name!r}")
        try:
            result = tool["handler"](args)
            is_err = isinstance(result, dict) and result.get("ok") is False
            text = json.dumps(result, indent=2, default=str, ensure_ascii=False)
            return {
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "content": [{"type": "text", "text": text}],
                    "isError": is_err,
                },
            }
        except Exception as exc:  # noqa: BLE001
            return {
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "content": [{"type": "text", "text": f"{type(exc).__name__}: {exc}"}],
                    "isError": True,
                },
            }

    return _error(req_id, -32601, f"method not found: {method!r}")


def main() -> int:
    # Force UTF-8 and LF line endings on Windows pipes (locale defaults to cp1252 + CRLF).
    if hasattr(sys.stdin, "reconfigure"):
        sys.stdin.reconfigure(encoding="utf-8")
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", newline="\n")

    for raw in sys.stdin:
        line = raw.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except ValueError as exc:
            _send(_error(None, -32700, f"parse error: {exc}"))
            continue
        if isinstance(msg, list):
            if not msg:
                _send(_error(None, -32600, "empty batch"))
                continue
            replies = []
            for item in msg:
                if not isinstance(item, dict):
                    replies.append(_error(None, -32600, "invalid request"))
                else:
                    rep = handle_message(item)
                    if rep is not None:
                        replies.append(rep)
            if replies:
                _send(replies)
            continue
        if not isinstance(msg, dict):
            _send(_error(None, -32600, "invalid request"))
            continue
        reply = handle_message(msg)
        if reply is not None:
            _send(reply)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
