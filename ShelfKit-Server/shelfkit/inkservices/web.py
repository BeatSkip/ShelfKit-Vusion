"""HTTP routes for InkServices and InkLayout (admin side, 127.0.0.1 only).

    GET  /api/inkapps                         apps, bindings, known tags, the grid
    GET  /api/inkapps/preview.png?app=&tag=   an app's screen for a tag (nothing pushed)
    GET  /api/inkapps/log?app=                the app's log
    GET  /api/inkapps/data?app=               what the app has stored (settings, data, tables)
    GET  /api/inkapps/layout?app=             the app's layout file, as text
    GET  /api/inkapps/source?app=             the app's own files (app.py, layout.xml, ...), read-only
    POST /api/inkapps/reload                  re-import every app (picks up edits)
    POST /api/inkapps/grid     {grid}         save the Apps grid: order and groups
    POST /api/inkapps/disable  {app}          stop it everywhere and stop importing it
    POST /api/inkapps/enable   {app}
    POST /api/inkapps/orientation {app, orientation}  portrait, landscape, portrait-flipped,
                                         landscape-flipped, or "" for what the app says
    POST /api/inkapps/create   {id, title, ..., dry_run?}   the New app wizard
    POST /api/inkapps/install/look  {url}     the apps in a git repository (https), with their code
    POST /api/inkapps/install  {job, app}     put one in inkapps/, disabled
    POST /api/inkapps/update/check {app}      what the newest version would change
    POST /api/inkapps/update   {job}          checkpoint and write those changes
    POST /api/inkapps/remove   {app}          take it out; its folder goes to data/removed-apps/
    GET  /api/layout/icons                    InkLayout's pixel icons, as rows ('#' ink, 'r' red, 'w' white, '.' nothing; 12 or 32 rows)
    POST /api/inkapps/bind     {tag, app, config?}
    POST /api/inkapps/unbind   {tag}
    POST /api/inkapps/config   {tag, config}
    POST /api/inkapps/action   {tag, action, value?}     what a phone button will do
    POST /api/inkapps/open     {tag}                     what an NFC tap will do
    POST /api/inkapps/refresh  {tag, force?}    runs the app's timers, then redraws;
                                                force: redraw and send, no timers
    POST /api/layout/render    {layout, data?, tag?, display?}
                               -> {ok, png (base64), diagnostics, boxes, layout, display}
    GET  /api/layout/displays                 the display presets
    GET  /api/layout/skill?display=&orientation=   the InkLayout skill file (Markdown)

webapp.Handler calls handle_get / handle_post first; they return False for a path
that is not theirs.
"""

from __future__ import annotations

import base64
import io
from http import HTTPStatus

from .. import displays, inklayout
from ..inklayout import sprites
from . import install
from .screen import AppError

_HEX = set("0123456789ABCDEF")
_SOURCE = {".py", ".xml", ".md", ".txt", ".json", ".toml", ".sprite"}   # what "Open the code" shows


def _hex(value) -> str | None:
    tag = str(value or "").strip().upper()
    return tag if tag and len(tag) <= 4 and set(tag) <= _HEX else None


def _host(handler):
    host = getattr(handler.app, "inkhost", None)
    if host is None:
        handler._error("InkServices is off (the server runs without a store)",
                       HTTPStatus.SERVICE_UNAVAILABLE)
    return host


def _tags(app) -> list[dict]:
    with app.lock:
        known = sorted(set(app.tags) | set(app.tag_meta))
        return [{"id": f"{a:04X}", "alias": (app.tag_meta.get(a) or {}).get("alias")}
                for a in known]


def handle_get(handler, path: str, query: dict) -> bool:
    if path == "/api/layout/displays":
        handler._json({"displays": displays.presets(), "default": displays.DEFAULT_PRESET})
        return True
    if path == "/api/layout/skill":
        from ..inklayout import skill
        q = {k: (v or [""])[0] for k, v in query.items()}
        orientation = "landscape" if q.get("orientation") == "landscape" else "portrait"
        md = skill.skill_markdown(q.get("display") or None, orientation)
        handler._send(HTTPStatus.OK, md.encode("utf-8"), "text/markdown; charset=utf-8")
        return True
    if path == "/api/layout/icons":
        from ..inklayout import icons
        handler._json({"size": icons.BASE, "icons": dict(icons.ICONS)})
        return True
    if not path.startswith("/api/inkapps"):
        return False
    host = _host(handler)
    if host is None:
        return True
    q = {k: (v or [""])[0] for k, v in query.items()}
    if path == "/api/inkapps":
        base, local = handler.app.tag_page_base()
        handler._json({"apps": host.apps(), "bindings": host.store.app_bindings(),
                       "tags": _tags(handler.app), "grid": host.layout(),
                       "phone_base": base, "phone_base_local": local})
    elif path == "/api/inkapps/preview.png":
        tag = _hex(q.get("tag") or "0000")
        if tag is None:
            handler._error("tag is a hex id such as 0101")
            return True
        try:
            png = (host.preview_png(q["app"], tag) if q.get("app") else host.render_png(tag))
        except AppError as exc:
            handler._error(str(exc), HTTPStatus.UNPROCESSABLE_ENTITY)
            return True
        handler._send(HTTPStatus.OK, png, "image/png")
    elif path == "/api/inkapps/data":
        result = host.app_data(q.get("app", ""))
        if not result.get("ok"):
            handler._error(result["error"], HTTPStatus.NOT_FOUND)
            return True
        handler._json(result)
    elif path == "/api/inkapps/log":
        handler._json({"log": host.log(q.get("app", ""))})
    elif path == "/api/inkapps/layout":
        item = host.loaded.get(q.get("app", ""))
        layout = item.app.layout_path() if item and item.app else None
        if layout is None or not layout.is_file():
            handler._error("that app has no layout file", HTTPStatus.NOT_FOUND)
            return True
        handler._send(HTTPStatus.OK, layout.read_bytes(), "text/plain; charset=utf-8")
    elif path == "/api/inkapps/source":
        app_id = q.get("app", "")
        if app_id not in {a["id"] for a in host.apps()}:
            handler._error("no such app", HTTPStatus.NOT_FOUND)
            return True
        item = host.loaded.get(app_id)
        folder = item.path if item else host.root / app_id
        files = []
        for f in sorted(folder.iterdir(), key=lambda f: (f.name != "app.py", f.name)):
            if f.is_file() and f.suffix in _SOURCE and f.stat().st_size <= 256_000:
                files.append({"name": f.name, "text": f.read_text(encoding="utf-8", errors="replace")})
        handler._json({"folder": str(folder), "files": files})
    else:
        handler._error(f"no such path {path}", HTTPStatus.NOT_FOUND)
    return True


_INSTALL = {
    "/api/inkapps/install/look": lambda host, b: install.look(host, *install.parse_link(b.get("url"))),
    "/api/inkapps/install": lambda host, b: install.install(host, b.get("job"), str(b.get("app") or "")),
    "/api/inkapps/update/check": lambda host, b: install.check_update(host, str(b.get("app") or "")),
    "/api/inkapps/update": lambda host, b: install.update(host, b.get("job")),
    "/api/inkapps/remove": lambda host, b: install.remove(host, str(b.get("app") or "")),
}


def handle_post(handler, path: str, body: dict) -> bool:
    if path == "/api/layout/render":
        # <image src> needs an app's folder; files: its unsaved .sprite texts, from the editor
        assets = None
        host = _host(handler) if body.get("app") else None
        item = host.loaded.get(str(body.get("app"))) if host is not None else None
        if item is not None:
            unsaved = body.get("files") if isinstance(body.get("files"), dict) else {}
            assets = sprites.Assets(getattr(item.app, "folder", None) or item.path,
                                    {str(k): str(v) for k, v in unsaved.items()
                                     if str(k).endswith(".sprite")})
        result = inklayout.render(str(body.get("layout") or ""),
                                  body.get("data") if isinstance(body.get("data"), dict) else {},
                                  tag=body.get("tag") if isinstance(body.get("tag"), dict) else None,
                                  display=body.get("display") or None, assets=assets)
        buf = io.BytesIO()
        result.image.save(buf, format="PNG")
        handler._json({"ok": result.ok, "png": base64.b64encode(buf.getvalue()).decode("ascii"),
                       "diagnostics": result.diagnostics, "boxes": result.boxes,
                       "layout": result.layout, "display": result.display,
                       "size": list(result.image.size)})
        return True
    if not path.startswith("/api/inkapps"):
        return False
    host = _host(handler)
    if host is None:
        return True
    if path == "/api/inkapps/reload":
        host.reload()
        handler._json({"ok": True, "apps": host.apps()})
        return True
    if path == "/api/inkapps/grid":
        handler._json(host.set_layout(body.get("grid")))
        return True
    if path in ("/api/inkapps/disable", "/api/inkapps/enable"):
        app_id = str(body.get("app") or "")
        handler._json(host.disable(app_id) if path.endswith("disable") else host.enable(app_id))
        return True
    if path == "/api/inkapps/orientation":
        handler._json(host.set_orientation(str(body.get("app") or ""),
                                           str(body.get("orientation") or "") or None))
        return True
    if path == "/api/inkapps/create":
        handler._json(host.create(body, dry_run=bool(body.get("dry_run"))))
        return True
    if path in _INSTALL:
        try:
            handler._json(_INSTALL[path](host, body))
        except (install.InstallError, AppError) as exc:
            handler._json({"ok": False, "error": str(exc)})
        return True

    tag = _hex(body.get("tag"))
    if tag is None:
        handler._error("tag is a hex id such as 0101")
        return True
    if path == "/api/inkapps/bind":
        config = body.get("config") if isinstance(body.get("config"), dict) else None
        handler._json(host.bind(tag, str(body.get("app") or ""), config))
    elif path == "/api/inkapps/unbind":
        handler._json(host.unbind(tag))
    elif path == "/api/inkapps/config":
        config = body.get("config")
        if not isinstance(config, dict):
            handler._error("config is an object of field: value")
            return True
        handler._json(host.set_config(tag, config))
    elif path == "/api/inkapps/action":
        value = body.get("value")
        handler._json(host.run_action(tag, str(body.get("action") or ""),
                                      None if value is None else str(value)))
    elif path == "/api/inkapps/open":
        handler._json(host.simulate_tap(tag))
    elif path == "/api/inkapps/refresh":
        if body.get("force"):
            handler._json(host.refresh(tag, force=True))
        else:                                   # Refresh now: fresh data, then redraw
            handler._json(host.update_now(tag))
    else:
        handler._error(f"no such path {path}", HTTPStatus.NOT_FOUND)
    return True
