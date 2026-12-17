"""What an app author imports: InkApp and the TagContext its callbacks receive.

    from shelfkit.inkservices import InkApp

    app = InkApp("hello", title="Hello")
    app.config_field("greeting", label="Greeting", default="Hello")

    @app.render
    def draw(tag, canvas):
        canvas.text((6, 6), tag.config["greeting"], size=18)

    @app.button("Press me")
    def press(tag):
        tag.data["n"] = tag.data.get("n", 0) + 1

    @app.every(minutes=30)
    def update(tag):
        tag.data["wx"] = tag.fetch_json("https://api.example/forecast", {"q": "x"})

The app never talks to the server directly: everything arrives in the TagContext
and everything it changes goes back through it. That is what lets the host move
apps into their own process later without changing app code.
"""

from __future__ import annotations

import json
import math
import re
import sqlite3
import time
import urllib.parse
import urllib.request
from dataclasses import dataclass, field
from datetime import date, datetime
from typing import Callable, Literal

from ..displays import DisplayPreset

LOG_KEEP = 200
# portrait 152x296, landscape 296x152; "-flipped" turns the picture upside down on the
# glass, for a tag mounted the other way up. The app always draws it upright.
ORIENTATIONS = ("portrait", "landscape", "portrait-flipped", "landscape-flipped")
MIN_TIMER_MINUTES = 1          # a timer redraws and may push: never faster than this
FETCH_LIMIT = 2_000_000        # bytes an app may fetch in one call


def http_json(url: str, params: dict | None = None, timeout: float = 10.0):
    """GET a JSON document. What tag.fetch_json does unless the host gives another
    fetcher (tests do). No cookies, no credentials, a generic User-Agent."""
    if not url.startswith(("https://", "http://")):
        raise ValueError(f"fetch_json wants an http(s) URL, not {url!r}")
    if params:
        url += ("&" if "?" in url else "?") + urllib.parse.urlencode(params)
    req = urllib.request.Request(url, headers={"User-Agent": "ShelfKit-InkServices",
                                               "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as res:  # noqa: S310 - http(s) checked above
        body = res.read(FETCH_LIMIT + 1)
    if len(body) > FETCH_LIMIT:
        raise ValueError(f"{url} sent more than {FETCH_LIMIT} bytes")
    return json.loads(body.decode("utf-8"))


def slug(label: str) -> str:
    s = re.sub(r"[^a-z0-9]+", "-", label.lower()).strip("-")
    return s or "action"


@dataclass
class Control:
    id: str
    kind: Literal["button", "text"]
    label: str
    placeholder: str
    fn: Callable

    def as_dict(self) -> dict:
        return {"id": self.id, "kind": self.kind, "label": self.label,
                "placeholder": self.placeholder}


@dataclass
class Timer:
    id: str
    minutes: float
    fn: Callable

    def as_dict(self) -> dict:
        return {"id": self.id, "minutes": self.minutes}


FIELD_TYPES = ("text", "time", "date", "number", "choice", "toggle")
_ON, _OFF = ("true", "1", "yes", "on"), ("false", "0", "no", "off")


@dataclass
class ConfigField:
    key: str
    label: str
    default: str | bool = ""
    type: str = "text"
    options: list = field(default_factory=list)     # choice: [[value, label], ...]
    min: float | None = None                        # number
    max: float | None = None
    step: float | None = None
    help: str = ""

    def clean(self, value) -> str | bool:
        """The value as it is stored, or ValueError saying what is wrong with it."""
        if self.type == "toggle":
            text = str(value).strip().lower()
            if text in _ON + _OFF:
                return text in _ON
            raise ValueError(f"{self.label}: {value!r} is not on or off")
        text = str(value)
        if self.type == "text":
            return text
        text = text.strip()
        if self.type == "time":
            m = re.fullmatch(r"(\d{1,2}):(\d{2})", text)
            if not m or int(m[1]) > 23 or int(m[2]) > 59:
                raise ValueError(f"{self.label}: {text!r} is not a time such as 20:00")
            return f"{int(m[1]):02d}:{m[2]}"
        if self.type == "date":
            try:
                return date.fromisoformat(text).isoformat()
            except ValueError:
                raise ValueError(f"{self.label}: {text!r} is not a date such as 2026-12-31") from None
        if self.type == "number":
            text = text.replace(",", ".")
            try:
                number = float(text)
            except ValueError:
                number = math.nan
            if not math.isfinite(number):
                raise ValueError(f"{self.label}: {text!r} is not a number")
            if self.min is not None and number < self.min:
                raise ValueError(f"{self.label}: {text} is less than {self.min}")
            if self.max is not None and number > self.max:
                raise ValueError(f"{self.label}: {text} is more than {self.max}")
            if self.step:
                steps = (number - (self.min or 0)) / self.step
                if abs(steps - round(steps)) > 1e-6:
                    raise ValueError(f"{self.label}: {text} is not in steps of {self.step}")
            return text
        if text not in [v for v, _ in self.options]:
            raise ValueError(f"{self.label}: {text!r} is not one of {', '.join(v for v, _ in self.options)}")
        return text

    def as_dict(self) -> dict:
        return {"key": self.key, "label": self.label, "default": self.default, "type": self.type,
                "options": self.options, "min": self.min, "max": self.max, "step": self.step,
                "help": self.help}


@dataclass
class TagContext:
    """One tag, as an app callback sees it.

    data   - this tag's working data; change it in place, the host saves it
    shared - data shared by every tag running the app, saved the same way
    config - the user's settings for this tag (field defaults filled in)
    db     - the app's own SQLite database for its own tables (None in the
             render CLI); commit what you write
    now    - the time to draw for (the host's clock, so tests can pick one)
    """
    hex_id: str
    alias: str | None
    notes: str | None
    config: dict
    data: dict
    shared: dict
    db: sqlite3.Connection | None
    battery: float | None
    display: DisplayPreset
    now: datetime = field(default_factory=datetime.now)
    logs: list = field(default_factory=list)
    fetch: Callable | None = None           # (url, params, timeout) -> JSON; host-supplied
    tokens: Callable | None = None          # name -> str | None; Settings > AI services
    vars: dict = field(default_factory=dict)   # the app's variables (Develop > Settings)
    secrets: Callable | None = None         # name -> str | None; the app's secrets, then API tokens

    def log(self, msg: str) -> None:
        """A line in the app's log (Apps tab), stamped with the tag's id by the host."""
        self.logs.append([time.time(), str(msg)])
        del self.logs[:-LOG_KEEP]

    def fetch_json(self, url: str, params: dict | None = None, timeout: float = 10.0):
        """GET a JSON web API. Use it from @app.every or a button, never from
        @app.data or @app.render: those run on every redraw. Raises on failure; the
        host logs it and keeps the old screen."""
        return (self.fetch or http_json)(url, params, timeout)

    def token(self, name: str) -> str | None:
        """An API token the owner saved under Settings > AI services > API tokens
        (a weather service's key, say), so it never has to be written in app.py.
        None when there is no token by that name."""
        return self.tokens(name) if self.tokens else None

    def var(self, name: str, default: str | None = None) -> str | None:
        """A variable of the app, set in Develop > Settings (the same for every tag):
        a city, a URL, a threshold. Always a string; default when it is not set."""
        return self.vars.get(name, default)

    def secret(self, name: str) -> str | None:
        """A secret of the app (an API key, a password), set in Develop > Settings and never
        written in the app's files. Falls back to the global API token of the same name
        (Settings > AI services). None when neither exists."""
        if self.secrets:
            return self.secrets(name)
        return self.token(name)


PAGE_LIMIT = 60          # blocks on a phone page


def page_blocks(items) -> list[dict]:
    """What @app.page returns, checked and made uniform: [{kind, text, value?, url?}].

        "a paragraph"                          kind text
        ("Label", "value")                     kind fact (a row of a small table)
        {"heading": "This week"}               kind heading
        {"note": "small, grey"}                kind note
        {"link": "Forecast", "url": "https://..."}   kind link (http and https only)
    """
    if items is None:
        return []
    if isinstance(items, (str, tuple, dict)):
        items = [items]
    out = []
    for item in list(items)[:PAGE_LIMIT]:
        if isinstance(item, str):
            out.append({"kind": "text", "text": item})
        elif isinstance(item, tuple) and len(item) == 2:
            out.append({"kind": "fact", "text": str(item[0]), "value": str(item[1])})
        elif isinstance(item, dict) and "heading" in item:
            out.append({"kind": "heading", "text": str(item["heading"])})
        elif isinstance(item, dict) and "note" in item:
            out.append({"kind": "note", "text": str(item["note"])})
        elif isinstance(item, dict) and "link" in item:
            url = str(item.get("url") or "")
            if not re.match(r"https?://", url):
                raise ValueError(f"page link {item['link']!r}: the url must start with http:// or https://")
            out.append({"kind": "link", "text": str(item["link"]), "url": url})
        else:
            raise ValueError(f"@app.page: cannot show {item!r} (use a string, a (label, value) pair, "
                             "or a dict with heading, note or link)")
    return out


class InkApp:
    """An app. Its screen comes from one of two places:

    layout="layout.xml"  an InkLayout file in the app's folder (Documentation/InkLayout.md),
                         filled with what @app.data returns (default: tag.data)
    @app.render          a Python function drawing on a Canvas; wins over a layout

    icon="pill" picks the app's icon on the Apps tab from InkLayout's pixel icons
    (the same ones <icon name="..."> draws); without one the tab shows its initial.
    """

    def __init__(self, app_id: str, title: str = "", description: str = "",
                 layout: str | None = None, icon: str | None = None,
                 phone_screen: bool = True, orientation: str | None = None) -> None:
        if not re.fullmatch(r"[a-z0-9][a-z0-9_-]*", app_id):
            raise ValueError(f"app id {app_id!r}: use lower-case letters, digits, - and _")
        if orientation is not None and orientation not in ORIENTATIONS:
            raise ValueError(f"orientation {orientation!r}: use one of {', '.join(ORIENTATIONS)}")
        # how the screen sits on the tag; None = what layout.xml says, else portrait. The
        # owner can change it on the Apps page, which wins over this.
        self.orientation = orientation
        self.id = app_id
        self.title = title or app_id
        self.description = description
        self.layout = layout
        self.icon = icon or None
        self.folder = None                      # set by the loader: the app's own folder
        self.render_fn: Callable | None = None
        self.data_fn: Callable | None = None
        self.on_open_fn: Callable | None = None
        self.on_tap_fn: Callable | None = None
        self.page_fn: Callable | None = None
        self.phone_screen = bool(phone_screen)  # the phone page shows the tag's screen at the top
        self.controls: list[Control] = []
        self.config_fields: list[ConfigField] = []
        self.timers: list[Timer] = []

    # ── declarations ───────────────────────────────────────────────────────
    def config_field(self, key: str, label: str = "", default: str | bool = "", type: str = "text",  # noqa: A002
                     options=None, min: float | None = None, max: float | None = None,  # noqa: A002
                     step: float | None = None, help: str = "") -> None:  # noqa: A002
        """A per-tag setting the user fills in on the Apps tab. type picks the input and
        what may be saved:
            "text"    anything
            "time"    "20:00"
            "date"    "2026-12-31"
            "number"  "7" or "52.09"; min, max and step limit it
            "choice"  one of options: ["a", "b"] or [("c", "Celsius"), ("f", "Fahrenheit")]
            "toggle"  a switch
        tag.config[key] is a string (call int() or float() on a number), except a toggle,
        which is True or False. A setting left empty is the default. help is a line under it."""
        if any(f.key == key for f in self.config_fields):
            raise ValueError(f"config field {key!r} declared twice")
        if type not in FIELD_TYPES:
            raise ValueError(f"config field {key!r}: type is one of {', '.join(FIELD_TYPES)}")
        choices = [[str(o[0]), str(o[1])] if isinstance(o, (tuple, list)) else [str(o), str(o)]
                   for o in options or []]
        if type == "choice" and not choices:
            raise ValueError(f"config field {key!r}: a choice needs options=[...]")
        made = ConfigField(key, label or key, default, type, choices, min, max, step, help)
        if type == "toggle":
            made.default = made.clean(default) if default != "" else False
        elif type != "text" and default != "":
            made.default = made.clean(default)
        self.config_fields.append(made)

    def config_defaults(self) -> dict:
        return {f.key: f.default for f in self.config_fields}

    def check_config(self, config: dict) -> dict:
        """The settings as they are stored: each checked against its type, empty ones left
        out (they are the default). ValueError names the first that does not fit."""
        fields = {f.key: f for f in self.config_fields}
        out = {}
        for key, value in config.items():
            if value is None or value == "":
                continue
            out[key] = fields[key].clean(value) if key in fields else value
        return out

    def read_config(self, stored: dict) -> dict:
        """Stored settings with the defaults filled in. A toggle is always True or False,
        also when an older version of the app stored something else under its name."""
        out = {**self.config_defaults(), **stored}
        for f in self.config_fields:
            if f.type == "toggle":
                try:
                    out[f.key] = f.clean(out[f.key])
                except ValueError:
                    out[f.key] = f.default
        return out

    def render(self, fn: Callable) -> Callable:
        """@app.render: fn(tag, canvas) draws the tag's screen."""
        self.render_fn = fn
        return fn

    def data(self, fn: Callable) -> Callable:
        """@app.data: fn(tag) -> dict, what the layout sees as `data`. Read-only: it
        runs on every redraw, so change nothing here (that is what actions are for)."""
        self.data_fn = fn
        return fn

    def layout_path(self):
        """The layout file, or None when the app draws in Python."""
        if not self.layout or self.folder is None:
            return None
        from pathlib import Path
        return Path(self.folder) / self.layout

    def page(self, fn: Callable) -> Callable:
        """@app.page: fn(tag) returns extra content for the phone page (what an NFC tap
        opens), shown under the tag's screen and above the buttons. Return a list of:
            "a paragraph"                          plain text
            ("Label", "value")                     a row of a small table of facts
            {"heading": "This week"}               a heading
            {"note": "small, grey text"}
            {"link": "Forecast", "url": "https://..."}
        It runs on every page view, so it only reads (tag.data, tag.var...); never fetch.
        The page has no scripts and no HTML of the app's own: this is all it can add.
        InkApp(..., phone_screen=False) leaves the tag's screen off the page."""
        self.page_fn = fn
        return fn

    def on_open(self, fn: Callable) -> Callable:
        """@app.on_open: fn(tag) runs when a phone opens the tag's page (the link an NFC
        tap gives it). Needs the phone to reach the server's web address."""
        self.on_open_fn = fn
        return fn

    def on_tap(self, fn: Callable) -> Callable:
        """@app.on_tap: fn(tag) runs when the tag itself reports an NFC tap over the radio:
        any phone or NFC reader held to it, whether or not a page opens. It comes through the
        hub, so it works without the phone page or the web address, as long as the server
        runs. Only the app on that tag hears it. The screen is redrawn after, and the tag
        picks it up at its follow-up poll a few seconds later. A phone that also opens the
        page runs on_open as well, so an app with both should not count a tap twice."""
        self.on_tap_fn = fn
        return fn

    def every(self, minutes: float = 0, hours: float = 0, days: float = 0):
        """@app.every(minutes=30), @app.every(hours=2), @app.every(days=1): fn(tag) runs every
        so often for each tag the app runs on, and once when it is put on a tag. The screen is redrawn afterwards and sent
        only if it changed, so a timer that changes nothing costs the tag nothing.
        Draw no clock on the screen unless it is the point: it changes every time."""
        minutes = minutes + hours * 60 + days * 1440
        if minutes < MIN_TIMER_MINUTES:
            raise ValueError(f"@app.every: at least {MIN_TIMER_MINUTES} minute")

        def deco(fn: Callable) -> Callable:
            tid = getattr(fn, "__name__", "timer")
            if any(t.id == tid for t in self.timers):
                tid = f"{tid}-{len(self.timers) + 1}"
            self.timers.append(Timer(tid, float(minutes), fn))
            return fn
        return deco

    def _add(self, kind, label: str, action_id: str | None, placeholder: str = ""):
        cid = action_id or slug(label)

        def deco(fn: Callable) -> Callable:
            if self.action(cid) is not None:
                raise ValueError(f"action {cid!r} declared twice in app {self.id!r}")
            self.controls.append(Control(cid, kind, label, placeholder, fn))
            return fn
        return deco

    def button(self, label: str, id: str | None = None):  # noqa: A002 - reads well for authors
        """@app.button("Took my pill"): fn(tag) runs when the button is pressed."""
        return self._add("button", label, id)

    def text_input(self, label: str, placeholder: str = "", id: str | None = None):  # noqa: A002
        """@app.text_input("Message"): fn(tag, text) runs when text is sent."""
        return self._add("text", label, id, placeholder)

    # ── lookups ────────────────────────────────────────────────────────────
    def action(self, action_id: str) -> Control | None:
        return next((c for c in self.controls if c.id == action_id), None)

    def describe(self) -> dict:
        return {"id": self.id, "title": self.title, "description": self.description,
                "icon": self.icon,
                "controls": [c.as_dict() for c in self.controls],
                "config_fields": [f.as_dict() for f in self.config_fields],
                "has_render": self.render_fn is not None or bool(self.layout),
                "layout": self.layout if self.render_fn is None else None,
                "has_on_open": self.on_open_fn is not None,
                "has_on_tap": self.on_tap_fn is not None,
                "orientation": self.orientation,
                "has_page": self.page_fn is not None,
                "timers": [t.as_dict() for t in self.timers]}
