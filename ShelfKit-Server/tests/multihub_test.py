#!/usr/bin/env python3
"""Several hubs at once, and what Windows calls their ports.

    py -3.12 ShelfKit-Server/tests/multihub_test.py

No hardware: the hubs are fakes that answer like the firmware does (P, V, Q, U, S, B, N).
Galileo (868 MHz) on pane a serves Europa 0100, Juno (CC2531, channel 25) on pane b serves
Ganymede 6C87, and everything sent to a tag must go out through its own hub only. The
Windows half feeds serial_link a made-up port list and made-up PnP records.

Exit code 0 = everything passed.
"""

from __future__ import annotations

import json
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

from PIL import Image

SERVER = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SERVER))

from shelfkit import app as app_mod, hubhost, mcp_server, serial_link, webapp  # noqa: E402
from shelfkit.app import App  # noqa: E402
from shelfkit.serial_link import PortSpec  # noqa: E402
from shelfkit.store import Store  # noqa: E402
from shelfkit.win_ports import WinPort  # noqa: E402

FAILED: list[str] = []

GALILEO = ("*** ShelfKit hub, node 0001 net 5a dump=1 batch=1 show=1 unarm=1 wait=1 bgshow=1 "
           "led=1 win=1 mc=1 radio=0 board=a1 fw=1.1.0-70")
JUNO = ("*** ShelfKit hub, node 0001 net 5a dump=1 batch=1 show=0 unarm=1 board=a2 led=1 "
        "radio=cc2531 ch=25 fw=1.1.0-70")
VOYAGER = ("*** ShelfKit hub, node 0001 net 5a dump=1 batch=1 show=0 board=a3 led=1 "
           "chip=CC2500 ch=3 mcu=rp2350 fw=1.1.0-70")
EUROPA, GANYMEDE = 0x0100, 0x6C87


def check(name: str, ok: bool, detail=None) -> None:
    if ok:
        print(f"  PASS {name}")
        return
    FAILED.append(name)
    print(f"  FAIL {name}" + (f"  <<< {detail}" if detail is not None else ""))


def wait_for(ready, timeout: float = 5.0) -> bool:
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if ready():
            return True
        time.sleep(0.01)
    return bool(ready())


class FakeHub:
    """A serial port with a hub behind it. `banner` None: a device that never answers."""

    def __init__(self, banner: str | None) -> None:
        self.banner = banner
        self.written: list[str] = []
        self.armed: set[int] = set()
        self.deaf: set[int] = set()         # tags that acknowledge nothing
        self.buf = bytearray()
        self.is_open = self.dtr = self.rts = False
        self.baudrate = 115200

    def open(self) -> None:
        self.is_open = True

    def close(self) -> None:
        self.is_open = False

    @property
    def in_waiting(self) -> int:
        return len(self.buf)

    def flush(self) -> None:
        pass

    def read(self, n: int = 1) -> bytes:
        if not self.buf:
            time.sleep(0.002)
            return b""
        out = bytes(self.buf[:n])
        del self.buf[:n]
        return out

    def say(self, text: str) -> None:
        self.buf += (text + "\r\n").encode("latin-1")

    def poll(self, addr: int, board: int) -> None:
        """A tag checks in through this hub, which answers from its pre-arms. The hub logs
        its answer first: that is on the air before it has time to print the poll."""
        self.say(f"RSP {addr:04x} cmd={'01' if addr in self.armed else '00'}")
        self.say(f"POLL src={addr:04x} seq=01 rssi=-50 st=00 vdd=0300 up=3600s board={board:02x}")
        self.armed.discard(addr)

    def write(self, data) -> int:
        line = bytes(data).decode("latin-1").strip()
        self.written.append(line)
        if self.banner is None:
            return len(data)
        if line == "P":
            self.say("PONG")
        elif line == "V":
            self.say(self.banner)
        elif line[:1] == "Q":
            self.armed.add(int(line[1:5], 16))
            self.say("OK data")
        elif line[:1] == "U":
            self.armed.discard(int(line[1:5], 16))
            self.say("OK unarm")
        elif line[:1] in "SBN":
            raw = bytes.fromhex(line[1:])
            addr = int.from_bytes(raw[:2], "little")
            if addr in self.deaf:
                self.say(f"SENT {addr:04x} fail att=4")
            else:
                self.say(f"SENT {addr:04x} ok att=1"
                         + (f" win={raw[3]}" if line[0] == "N" else ""))
        else:
            self.say("ERR cmd")
        return len(data)

    def about(self, addr: int) -> list[str]:
        """The command lines that name this tag."""
        return ([w for w in self.written if w[:1] in "QUW" and w[1:5].lower() == f"{addr:04x}"]
                + self.data(addr))

    def data(self, addr: int) -> list[str]:
        first = addr.to_bytes(2, "little").hex()        # these carry it low byte first
        return [w for w in self.written if w[:1] in "SBN" and w[1:5].lower() == first]


PORTS: dict[str, FakeHub] = {}


def make_port(spec):
    return PORTS.setdefault(spec.port, FakeHub(None))


def jobs(app, addr, state):
    return [j for j in list(app.queue) if j["addr"] == addr and j["state"] == state]


def later(app, addr) -> None:
    """Minutes pass: the hub's last "nothing queued" to this tag is old news (the server
    does not push to a tag within 3 s of one, its receiver is closing)."""
    app.rsp_cmd.pop(addr, None)


def deliver(app, hub, addr, board, timeout=30.0) -> bool:
    """Let a tag check in until nothing is queued for it."""
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        left = [j for j in list(app.queue)
                if j["addr"] == addr and j["state"] in ("pending", "running")]
        if not left:
            return True
        if not app.sending and addr in hub.armed:
            later(app, addr)
            hub.poll(addr, board)
        time.sleep(0.15)
    return False


def two_hubs(store=None):
    PORTS.clear()
    PORTS.update({"COM_A": FakeHub(GALILEO), "COM_B": FakeHub(JUNO), "COM_C": FakeHub(VOYAGER)})
    app = App([PortSpec("A", "COM_A"), PortSpec("B", "COM_B")], auto_open=True, store=store)
    a, b = PORTS["COM_A"], PORTS["COM_B"]
    a.say(GALILEO)
    b.say(JUNO)
    wait_for(lambda: {"a", "b"} <= set(app.pane_caps))
    return app, a, b


def close(app) -> None:
    app.hubdisp.stop()
    for pane in app.panes.values():
        pane.worker.close()


# ── hubs ────────────────────────────────────────────────────────────────────
def test_two_hubs(tmp: Path) -> None:
    print("two hubs side by side")
    store = Store(tmp / "two.db")
    app, a, b = two_hubs(store)
    state = app.state()
    panes = {p["key"]: p for p in state["panes"]}
    check("both panes are hubs", [h["key"] for h in state["hubs"]] == ["a", "b"], state["hubs"])
    check("each with its own name and radio",
          [(h["title"], h["radio_text"]) for h in state["hubs"]]
          == [("Galileo", "868.3 MHz"), ("Juno", "cc2531 ch 25")],
          [(h["title"], h["radio_text"]) for h in state["hubs"]])
    check("each with its own capabilities",
          panes["a"]["caps"]["win"] is True and panes["b"]["caps"]["win"] is False
          and panes["b"]["caps"]["radio"] is None)
    check("hub and hub_caps are still the primary hub's",
          state["hub"] == "a" and state["hub_caps"]["banner"] == GALILEO)
    check("a second hub is not offered as the tag's debug port", app.tag_key() is None)
    check("only the sub-GHz hub has a duty cycle",
          panes["a"]["airtime"] and panes["b"]["airtime"] is None)

    app.heartbeat("b")
    check("the second hub has its own heartbeat",
          app.panes["b"].heartbeat["state"] == "ok" and "P" in b.written)
    app.heartbeat("a")
    time.sleep(0.8)                              # what a banner sets off (_on_hub_boot)
    check("a 2.4 GHz hub gets no radio profile command",
          not any(w.startswith("F") for w in b.written), b.written)

    print("a tag belongs to the hub that hears it")
    a.poll(EUROPA, 0x11)
    b.poll(GANYMEDE, 0x13)
    wait_for(lambda: len(app.tag_hub) == 2 and (app.tag_meta.get(GANYMEDE) or {}).get("board"))
    check("each tag is on its own hub", app.tag_hub == {EUROPA: "a", GANYMEDE: "b"}, app.tag_hub)
    info = app.state()["tag_info"]
    check("the state says so", info[str(EUROPA)]["hub"] == "a" and info[str(GANYMEDE)]["hub"] == "b")
    check("tags are counted per hub", [h["tags"] for h in app.state()["hubs"]] == [1, 1])

    print("commands, pre-arms and pushes stay on it")
    a.written.clear()
    b.written.clear()
    app.queue_poll_interval(EUROPA, 1800)
    app.queue_poll_interval(GANYMEDE, 1800)
    check("pre-arms go to each tag's hub",
          wait_for(lambda: EUROPA in a.armed and GANYMEDE in b.armed)
          and GANYMEDE not in a.armed and EUROPA not in b.armed, (a.armed, b.armed))
    check("the hubs' pre-arms are counted apart",
          app.airtime()["armed"] == 1 and dict(app._armed_on) == {EUROPA: "a", GANYMEDE: "b"})
    check("both commands arrive",
          deliver(app, a, EUROPA, 0x11) and deliver(app, b, GANYMEDE, 0x13)
          and len(jobs(app, EUROPA, "done")) == 1 and len(jobs(app, GANYMEDE, "done")) == 1,
          app.queue_jobs())
    check("the Ganymede tag took its interval", app.tag_meta[GANYMEDE]["poll_s"] == 1800)

    from PIL import Image
    image = tmp / "frame.png"
    Image.new("RGB", (152, 296), "white").save(image)
    for addr in (EUROPA, GANYMEDE):
        got = app.enqueue("image", addr, "push", path=str(image))
        check(f"an image is queued for {addr:04X}", got.get("ok") is True, got)
    wait_for(lambda: EUROPA in a.armed and GANYMEDE in b.armed)
    check("both images arrive",
          deliver(app, a, EUROPA, 0x11) and deliver(app, b, GANYMEDE, 0x13)
          and len(jobs(app, EUROPA, "done")) == 2 and len(jobs(app, GANYMEDE, "done")) == 2,
          app.queue_jobs())
    check("the images went out as data", a.data(EUROPA) and b.data(GANYMEDE))
    check("Galileo never got a line for the Ganymede tag", a.about(GANYMEDE) == [], a.about(GANYMEDE)[:3])
    check("Juno never got a line for the Europa tag", b.about(EUROPA) == [], b.about(EUROPA)[:3])

    print("both transfers at once")
    for addr in (EUROPA, GANYMEDE):
        app.enqueue("image", addr, "push", path=str(image))
    wait_for(lambda: EUROPA in a.armed and GANYMEDE in b.armed)
    later(app, EUROPA)
    later(app, GANYMEDE)
    a.poll(EUROPA, 0x11)
    wait_for(lambda: app.sending)
    b.poll(GANYMEDE, 0x13)                       # while the other hub's transfer runs
    check("a tag on the other hub joins the running transfer",
          wait_for(lambda: len(jobs(app, GANYMEDE, "done")) == 3
                   and len(jobs(app, EUROPA, "done")) == 3, 30.0), app.queue_jobs())
    check("still each on its own hub", not a.about(GANYMEDE) and not b.about(EUROPA))

    print("a tag that moves takes its pre-arm along")
    app.queue_poll_interval(EUROPA, 300)
    wait_for(lambda: EUROPA in a.armed)
    later(app, EUROPA)
    a.written.clear()
    app._tag_hub_at[EUROPA] -= 60
    a.poll(0x0101, 0x11)                         # (its neighbour stays)
    b.poll(EUROPA, 0x11)
    check("the new hub is armed and the old one is told to forget it",
          wait_for(lambda: EUROPA in b.armed and EUROPA not in a.armed)
          and a.about(EUROPA) == ["U0100"], (a.armed, a.about(EUROPA), b.about(EUROPA)))
    time.sleep(0.2)
    check("nothing is sent to a tag its new hub just told to sleep", b.data(EUROPA) == [],
          b.data(EUROPA))
    a.poll(EUROPA, 0x11)                         # well within HUB_STICKY_S
    time.sleep(0.2)
    check("a tag both hear at once does not flap", app.tag_hub[EUROPA] == "b", app.tag_hub)

    check("its command arrives through the new hub", deliver(app, b, EUROPA, 0x11)
          and b.data(EUROPA) and not a.data(EUROPA), app.queue_jobs())

    print("a hub that resets")
    app.queue_poll_interval(0x0101, 300)
    app.queue_poll_interval(GANYMEDE, 300)
    wait_for(lambda: 0x0101 in a.armed and GANYMEDE in b.armed)
    a.armed.clear()
    b.written.clear()
    a.say(GALILEO)                               # its boot banner
    check("gets its own tags' pre-arms again", wait_for(lambda: 0x0101 in a.armed), a.armed)
    check("the other hub's are left alone",
          b.about(GANYMEDE) == [] and app._armed_on.get(GANYMEDE) == "b", b.written)

    print("a tag that does not answer")
    a.deaf.add(0x0101)
    app.queue_poll_interval(0x0101, 300)
    app.queue_poll_interval(GANYMEDE, 300)
    wait_for(lambda: 0x0101 in a.armed and GANYMEDE in b.armed)
    later(app, 0x0101)
    a.poll(0x0101, 0x11)
    check("its command is being retried", wait_for(lambda: len(a.data(0x0101)) > 1))
    check("that does not hold up the other hub's tags", deliver(app, b, GANYMEDE, 0x13, 5.0),
          app.queue_jobs())
    close(app)
    store.close()


def test_routing_rules() -> None:
    print("which hub a tag goes to")
    app, _a, _b = two_hubs()
    for addr, board in ((0x0200, 0x11), (0x0201, 0x13), (0x0202, 0x24), (0x0203, None)):
        app.tag_meta[addr] = {"board": board}
    check("a tag never heard goes by its board",
          [app.hub_key_for(x) for x in (0x0200, 0x0201, 0x0202)] == ["a", "b", "b"])
    check("without a board it is the primary hub",
          app.hub_key_for(0x0203) == app.hub_key_for(None) == app.hub_key() == "a")
    app.tag_hub[0x0200] = "b"
    check("the hub that heard it wins over its board", app.hub_key_for(0x0200) == "b")
    app.close_pane("b")
    check("a closed hub does not", app.hub_key_for(0x0200) == "a")
    check("with no fitting hub open it is the primary one", app.hub_key_for(0x0201) == "a")
    app._armed.update({i: 0.0 for i in range(1000, 1032)})
    app._armed_on.update({i: "a" for i in range(1000, 1032)})
    app.open_pane("b")
    app.tag_hub[0x0201] = "b"
    app.enqueue("interval", 0x0201, "x", seconds=300)
    check("a full hub does not take the other one's slots",
          wait_for(lambda: app._armed_on.get(0x0201) == "b"))
    close(app)


def test_board_from_hub(tmp: Path) -> None:
    """A tag sends its board id only until a hub acknowledges it, then hourly. A hub that was
    plugged in before the server started has swallowed it: the hub's radio still tells an
    unknown tag's board, so Ganymede does not get a Europa image (which it would drop)."""
    print("the board of a tag that has not reported it")
    app, a, b = two_hubs()
    new, old, g1 = 0xB0CD, 0x0204, 0x0205
    b.say(f"POLL src={new:04x} seq=01 rssi=-80 up=840s att=1 hubrssi=-70 vdd=0317")
    a.say(f"POLL src={old:04x} seq=01 rssi=-50 up=840s att=1 hubrssi=-50 vdd=0300")
    wait_for(lambda: {new, old} <= set(app.tag_hub))
    check("heard by Juno: Ganymede's panel", app._display_of(new) == "vusion-7.4-bwry",
          app._display_of(new))
    check("... its service label too", app._service_label_args(new)["board_id"] == 0x13)
    check("... and the apps' canvas", app.ink_tag_info(f"{new:04X}")["display"] == "vusion-7.4-bwry")
    check("... and the page", app.state()["tag_info"][str(new)]["board"] == 0x13)
    info = app.state()["tag_info"][str(new)]
    check("... with its wide panel, marked as assumed",
          info["panel"] == [800, 480] and info["board_assumed"] is True, info)
    check("heard by Galileo: Europa", app._display_of(old) == "vusion-2.6-bwr"
          and app._board_of(old) == 0x11 and app._panel_of(old) == [152, 296])
    check("never heard: not known", app._board_of(0x0999) is None)
    app.pane_caps["a"] = {**app.pane_caps["a"], "board": 0xA3, "radio_name": "CC2500"}
    app.tags[g1] = 1
    app.tag_hub[g1] = "a"
    check("heard by Voyager: Io, 400 x 300", app._board_of(g1) == 0x12
          and app._panel_of(g1) == [400, 300])
    picture = tmp / "picture.png"
    Image.new("RGB", (400, 300), "white").save(picture)
    refused = app.enqueue("image", g1, "picture", path=str(picture))
    check("an image for Io is refused, not sent as a Europa one",
          not refused.get("ok") and not jobs(app, g1, "pending"), refused)
    b.say(f"POLL src={new:04x} seq=02 rssi=-80 up=900s att=1 hubrssi=-70 vdd=0317 board=24")
    wait_for(lambda: (app.tag_meta.get(new) or {}).get("board") == 0x24)
    check("what the tag reports wins", app._board_of(new) == 0x24
          and app.state()["tag_info"][str(new)]["board_assumed"] is False)
    close(app)


def test_picture_not_shown(tmp: Path) -> None:
    """The hub says "sent" once the tag has the frames. Whether the picture got on the glass is
    only in the tag's next report (img=<result>/<0.1 s>)."""
    print("a picture the tag did not show")
    store = Store(tmp / "shown.db")
    app, a, b = two_hubs(store)
    seq = [0x10]

    def report(hub, addr, img, fw="1.1.1-72", board="13", up=900):
        seq[0] += 1
        hub.say(f"POLL src={addr:04x} seq={seq[0]:02x} rssi=-60 up={up}s att=1 hubrssi=-60 vdd=0317 "
                f"fw={fw} avg=20uA life=900d{img} board={board}")
        before = app.tags.get(addr, 0)
        wait_for(lambda: app.tags.get(addr, 0) > before, 1.0)
        time.sleep(0.05)
        return (app.state()["tag_info"][str(addr)]["push"] or {})

    def failures(addr):
        return [e[4] for e in store.events_for(f"{addr:04X}", 100) if e[3] == "fail"]

    report(b, GANYMEDE, " img=3/0")
    app.tag_push[GANYMEDE] = ("shelf.png", time.time(), None)
    push = app.state()["tag_info"][str(GANYMEDE)]["push"]
    check("an older report says nothing about a new push", push["error"] is None and push["shown"] is False, push)
    push = report(b, GANYMEDE, " img=3/0")
    check("refused for its size", "another screen size" in (push["error"] or ""), push)
    check("it is in the tag's log", len(failures(GANYMEDE)) == 1 and "shelf.png" in failures(GANYMEDE)[0],
          failures(GANYMEDE))
    report(b, GANYMEDE, " img=3/0", up=4500)
    check("the hourly repeat is not logged again", len(failures(GANYMEDE)) == 1, failures(GANYMEDE))
    push = report(b, GANYMEDE, " img=4/0")
    check("broken off on the way", "arrive" in (push["error"] or ""), push)
    push = report(b, GANYMEDE, " img=2/0")
    check("a refresh that did not finish", "refresh" in (push["error"] or ""), push)
    push = report(b, GANYMEDE, " img=1/200")
    check("shown after all", push["error"] is None and push["shown"] is True, push)
    push = report(b, GANYMEDE, "")
    check("a report after a restart of the tag leaves it at that", push["shown"] is True, push)
    push = report(b, GANYMEDE, " img=0/0", fw="1.1.1-70")
    check("older Ganymede firmware drops it without a reason", "firmware" in (push["error"] or ""), push)
    app.tag_push[EUROPA] = ("x.png", time.time() - 1, None)
    push = report(a, EUROPA, " img=0/30", fw="1.1.0-67", board="11")
    check("Europa before -68 could not read its panel: not a failure", push["error"] is None, push)
    push = report(a, EUROPA, " img=0/30", fw="1.1.1-71", board="11")
    check("Europa's panel that did not react is one", "react" in (push["error"] or ""), push)
    close(app)
    store.close()


def test_report_is_no_tap() -> None:
    """Juno does not print the flag that tells a tap from an hourly report (pf=). Ganymede
    reports in full every hour and after each refresh: no app may take that for a tap."""
    print("a full report is not an NFC tap")
    app, a, b = two_hubs()
    line = ("POLL src={0:04x} seq={1:02x} rssi=-60 up={2}s att=1 hubrssi=-60 vdd=0317 "
            "fw=1.1.1-70 avg=20uA life=900d img=1/200 board=13")
    b.say(line.format(GANYMEDE, 1, 900))
    wait_for(lambda: app.tags.get(GANYMEDE))
    check("Ganymede's report is no tap", GANYMEDE not in app._tap_at, app._tap_at)
    a.say("POLL src=0100 seq=01 rssi=-50 up=900s att=1 hubrssi=-50 vdd=0300 fw=1.1.0-49 avg=20uA life=900d img=1/150")
    wait_for(lambda: app.tags.get(EUROPA))
    check("a report of firmware before the flag still is", EUROPA in app._tap_at)
    close(app)


def test_single_hub() -> None:
    print("one hub and a tag's debug port, as before")
    PORTS.clear()
    PORTS.update({"COM_A": FakeHub(GALILEO), "COM_T": FakeHub(None)})
    app = App([PortSpec("hub", "COM_A"), PortSpec("tag", "COM_T")], auto_open=True)
    PORTS["COM_T"].say("*** ShelfKit tag Europa")
    PORTS["COM_T"].say("log line")
    app.heartbeat("hub")
    app.heartbeat("tag")
    check("one hub, one debug port", app.hub_keys() == ["hub"] and app.tag_key() == "tag")
    check("nothing is ever written to the debug port", PORTS["COM_T"].written == [],
          PORTS["COM_T"].written)
    close(app)


def call(base: str, method: str, path: str, body=None):
    request = urllib.request.Request(base + path, method=method,
                                     data=None if body is None else json.dumps(body).encode(),
                                     headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(request, timeout=10) as answer:
            return answer.status, json.loads(answer.read())
    except urllib.error.HTTPError as exc:
        return exc.code, json.loads(exc.read())


def test_add_hubs(tmp: Path) -> None:
    print("adding a third hub")
    path = tmp / "add.db"
    store = Store(path)
    app, _a, b = two_hubs(store)
    server = webapp.serve(app, "127.0.0.1", 0)
    base = f"http://127.0.0.1:{server.server_address[1]}"
    code, got = call(base, "POST", "/api/hubs/add", {"port": "COM_C"})
    check("it gets a pane of its own", code == 200 and got["key"] == "c", (code, got.get("error")))
    check("it is asked who it is", wait_for(lambda: "c" in app.pane_caps, 8.0), PORTS["COM_C"].written)
    hubs = {h["key"]: h for h in call(base, "GET", "/api/state")[1]["hubs"]}
    check("three hubs are listed", list(hubs) == ["a", "b", "c"])
    check("the third is a Voyager", (hubs["c"]["title"], hubs["c"]["radio_text"])
          == ("Voyager", "CC2500 ch 3"), hubs["c"])
    code, got = call(base, "POST", "/api/hubs/add", {"port": "COM_B"})
    check("a port in use is refused", code == 409 and "already used" in got["error"], got.get("error"))
    code, got = call(base, "POST", "/api/pane/h9/add", {"port": "COM_D", "name": "Attic"})
    check("a pane can be added under a key of your own", code == 200 and "h9" in app.panes)
    code, got = call(base, "POST", "/api/pane/nope/open", {"port": "COM_E"})
    check("other actions on an unknown pane are still refused", code == 404)
    code, got = call(base, "POST", "/api/pane/No-Good/add", {"port": "COM_E"})
    check("a bad key is refused", code == 409, got)

    b.poll(GANYMEDE, 0x13)
    PORTS["COM_C"].poll(0x0300, 0x12)
    wait_for(lambda: app.tag_hub.get(0x0300) == "c" and app.tag_hub.get(GANYMEDE) == "b")

    with mock.patch.object(mcp_server, "_http", lambda method, url, body=None, **kw:
                           call(base, method, url, body)):
        status = mcp_server.tool_status({})
    check("the MCP status lists every hub",
          [(h["pane"], h["hub"], h["radio"]) for h in status["hubs"][:3]]
          == [("a", "Galileo", "868.3 MHz"), ("b", "Juno", "cc2531 ch 25"),
              ("c", "Voyager", "CC2500 ch 3")], status["hubs"])
    check("... and each tag's hub", {t["hex_id"]: t["hub_pane"] for t in status["tags"]}
          == {"6C87": "b", "0300": "c"}, status["tags"])

    code, _got = call(base, "POST", "/api/pane/h9/remove", {})
    check("an added pane is gone when removed", code == 200 and "h9" not in app.panes)
    time.sleep(0.2)
    server.shutdown()
    server.server_close()
    close(app)
    store.close()

    print("after a restart")
    store = Store(path)
    app = App([PortSpec("A", "COM_A"), PortSpec("B", "COM_C", guessed=True)], auto_open=True,
              store=store)
    check("the third hub is back on its port, the removed one is not",
          app.keys == ["a", "b", "c"] and app.panes["c"].spec.port == "COM_C"
          and app.panes["c"].worker.is_open, {k: p.spec.port for k, p in app.panes.items()})
    check("tags still know their hub", app.tag_hub == {GANYMEDE: "b", 0x0300: "c"}, app.tag_hub)
    check("the second hub is known before it says anything", app.hub_keys() == ["a", "b", "c"],
          app.hub_keys())
    check("routing works before the first poll",
          app.hub_key_for(GANYMEDE) == "b" and app.hub_key_for(0x0300) == "c")
    check("removing it works", app.remove_pane("c")["ok"] and app.keys == ["a", "b"]
          and 0x0300 not in app.tag_hub)
    close(app)
    store.close()
    store = Store(path)
    app = App([PortSpec("A", "COM_A"), PortSpec("B", "COM_B")], store=store)
    check("and it stays removed", app.keys == ["a", "b"] and 0x0300 not in app.tag_hub)
    close(app)
    store.close()


def test_rename(tmp: Path) -> None:
    print("renaming a hub")
    path = tmp / "rename.db"
    store = Store(path)
    app, _a, _b = two_hubs(store)
    server = webapp.serve(app, "127.0.0.1", 0)
    base = f"http://127.0.0.1:{server.server_address[1]}"
    code, got = call(base, "POST", "/api/pane/b/rename", {"label": "  Living room "})
    hubs = {h["key"]: h for h in call(base, "GET", "/api/state")[1]["hubs"]}
    check("it has the new name", code == 200 and hubs["b"].get("label") == "Living room", got)
    check("... and is still known as a Juno", hubs["b"]["title"] == "Juno")
    check("the other hub has none", hubs["a"].get("label") is None, hubs["a"])
    code, got = call(base, "POST", "/api/pane/a/rename", {"label": "living ROOM"})
    check("two hubs can't share a name", code == 409 and "Living room" in got["error"], got.get("error"))
    code, got = call(base, "POST", "/api/pane/a/rename", {"label": "x" * 25})
    check("a name is at most 24 characters", code == 409, got.get("error"))
    code, got = call(base, "POST", "/api/pane/a/rename", {"label": "a"})
    check("a name that is another pane's key or own name is refused",
          call(base, "POST", "/api/pane/a/rename", {"label": "B"})[0] == 409)
    call(base, "POST", "/api/pane/a/rename", {"label": ""})
    state = call(base, "GET", "/api/state")[1]
    check("the MCP tools find it by name", mcp_server._resolve_hub_pane(state, "living room") == "b")
    check("... and show the name", mcp_server._hubs_summary(state)[1].get("label") == "Living room")
    server.shutdown()
    server.server_close()
    close(app)
    store.close()

    store = Store(path)
    app = App([PortSpec("A", "COM_A"), PortSpec("B", "COM_B")], store=store)
    check("the name survives a restart", app.panes["b"].label == "Living room")
    app.rename_hub("b", "")
    check("an empty name takes it away", app.panes["b"].label is None)
    app.rename_hub("b", "Attic")
    app.remove_pane("b")
    check("removing the hub forgets its name", app.panes["b"].label is None
          and not store.settings().get("pane.b.label"))
    close(app)
    store.close()


def test_promote(tmp: Path) -> None:
    print("a hub on the second port")
    PORTS.clear()
    PORTS.update({"COM_A": FakeHub(GALILEO), "COM_B": FakeHub(JUNO)})
    store = Store(tmp / "promote.db")
    app = App([PortSpec("A", "COM_A"), PortSpec("B", "COM_B", guessed=True)], store=store)
    app.open_pane("a")
    PORTS["COM_A"].say(GALILEO)
    wait_for(lambda: "a" in app.pane_caps)
    got = app.add_hub("COM_B")
    check("a port the second pane already names is used there",
          got == {"ok": True, "key": "b"} and app.hub_keys() == ["a", "b"], got)
    check("it is probed", wait_for(lambda: "b" in app.pane_caps), PORTS["COM_B"].written)
    close(app)
    app = App([PortSpec("A", "COM_A"), PortSpec("B", "COM_B")], store=store)
    check("its role is kept", app.hub_keys() == ["a", "b"])
    close(app)
    store.close()


# ── Windows port names ──────────────────────────────────────────────────────
def info(device, description, hwid, vid=None, pid=None, serial_number=None):
    return SimpleNamespace(device=device, description=description, hwid=hwid, vid=vid, pid=pid,
                           serial_number=serial_number)


GUID = "#{86e0d1e0-8089-11d0-9ce4-08003e301f73}"
JUNO_PATH = r"\\?\usb#vid_0451&pid_16a8#juno-1" + GUID
BT_ID = r"BTHENUM\{00001101-0000-1000-8000-00805F9B34FB}_LOCALMFG&0000\A&1&0&000000000000_0"
BT = info("COM3", "Standard Serial over Bluetooth link (COM3)", BT_ID)
JUNO_INFO = info("COM3", "USB Serial Device (COM3)", "USB VID:PID=0451:16A8 SER=JUNO-1",
                 0x0451, 0x16A8, "JUNO-1")
REC_BT = WinPort("COM3", BT_ID, "Bluetooth Peripheral Device", r"\\?\bthenum#x" + GUID)
REC_JUNO = WinPort("COM3", r"USB\VID_0451&PID_16A8\JUNO-1", "ShelfKit Juno (CC2531)", JUNO_PATH)


def windows(infos, records):
    """serial_link as it sees a Windows PC with these ports."""
    return (mock.patch.object(serial_link.sys, "platform", "win32"),
            mock.patch.object(serial_link.list_ports, "comports", lambda: list(infos)),
            mock.patch.object(serial_link.win_ports, "records", lambda: list(records)))


def test_windows_names() -> None:
    print("Windows: the board's own name")
    hubble = info("COM7", "USB Serial Device (COM7)", "USB VID:PID=CAFE:4013", 0xCAFE, 0x4013, "H")
    voyager = info("COM8", "USB Serial Device (COM8)", "USB VID:PID=CAFE:4012", 0xCAFE, 0x4012, "V")
    other = info("COM9", "USB Serial Device (COM9)", "USB VID:PID=1234:5678", 0x1234, 0x5678, "O")
    ftdi = info("COM4", "USB-Enhanced-SERIAL CH9102 (COM4)", "USB VID:PID=1A86:55D4",
                0x1A86, 0x55D4, "F")
    records = [REC_JUNO,
               WinPort("COM7", r"USB\VID_CAFE&PID_4013\H", "ShelfKit Hubble (INA219)", "p7"),
               WinPort("COM8", r"USB\VID_CAFE&PID_4012&MI_00\7&1", "USB Serial Device", "p8"),
               WinPort("COM9", r"USB\VID_1234&PID_5678\O", "Somebody's gadget", "p9"),
               WinPort("COM4", r"USB\VID_1A86&PID_55D4\F", "USB Single Serial", "p4")]
    p1, p2, p3 = windows([JUNO_INFO, hubble, voyager, other, ftdi], records)
    with p1, p2, p3:
        got = dict(serial_link.available_ports())
        check("the USB product string replaces the driver's name",
              got["COM3"] == "ShelfKit Juno (CC2531) (COM3)"
              and got["COM7"] == "ShelfKit Hubble (INA219) (COM7)", got)
        check("a generic one falls back to the known USB ids", got["COM8"] == "Voyager (RP2350) (COM8)")
        check("other CDC boards get their name too", got["COM9"] == "Somebody's gadget (COM9)")
        check("a driver with a name of its own keeps it", got["COM4"] == ftdi.description)
        check("the board behind a port is known",
              serial_link.usb_board("COM3") == "Juno (CC2531)" and serial_link.usb_board("COM4") is None)
        check("without a clash a COM number stays one", serial_link.resolve_port("COM3") == "COM3")

    def broken():
        raise OSError("setupapi")
    p1, p2, _ = windows([JUNO_INFO, ftdi], [])
    with p1, p2, mock.patch.object(serial_link.win_ports, "records", broken):
        check("PnP trouble leaves pyserial's list",
              serial_link.available_ports() == [("COM3", JUNO_INFO.description),
                                                ("COM4", ftdi.description)])
    p1, p2, p3 = windows([JUNO_INFO], [])
    with p1, p2, p3:
        check("no records: still the known USB ids",
              serial_link.available_ports() == [("COM3", "Juno (CC2531) (COM3)")])


def test_windows_clash() -> None:
    print("Windows: two devices on COM3")
    for order in ([BT, JUNO_INFO], [JUNO_INFO, BT]):
        p1, p2, p3 = windows(order, [REC_BT, REC_JUNO])
        with p1, p2, p3:
            got = serial_link.available_ports()
            check("the USB stick is listed by its device path",
                  (JUNO_PATH, "ShelfKit Juno (CC2531) (COM3 \u2014 USB direct)") in got
                  and ("COM3", BT.description) in got and len(got) == 2, got)
            check("COM3 opens the USB stick", serial_link.resolve_port("COM3") == JUNO_PATH
                  and serial_link.resolve_port("com3") == JUNO_PATH)
            ser = ORIGINAL_MAKE(PortSpec("Juno", "COM3"))
            check("the port object gets the path", ser.port == JUNO_PATH, ser.port)
            check("both spellings are one port",
                  serial_link.port_id("COM3") == serial_link.port_id(JUNO_PATH.upper()))
    for platform in ("linux", "darwin"):
        with mock.patch.object(serial_link.sys, "platform", platform), \
                mock.patch.object(serial_link.win_ports, "records",
                                  mock.Mock(side_effect=AssertionError("asked Windows"))), \
                mock.patch.object(serial_link.list_ports, "comports", lambda: [BT, JUNO_INFO]), \
                mock.patch.object(serial_link.os.path, "exists", lambda p: p == "/dev/serial0"), \
                mock.patch.object(serial_link.os.path, "realpath", lambda p: "/dev/ttyS0"
                                  if p == "/dev/serial0" else p):
            check(f"{platform} is as it was", serial_link.available_ports()
                  == [("/dev/serial0", "Raspberry Pi UART (ttyS0)"), ("COM3", BT.description),
                      ("COM3", JUNO_INFO.description)]
                  and serial_link.resolve_port("COM3") == "COM3")
    p1, p2, p3 = windows([BT, JUNO_INFO], [REC_BT, REC_JUNO])
    with p1, p2, p3:
        PORTS.clear()
        PORTS.update({"COM3": FakeHub(JUNO)})
        app = App([PortSpec("A", "COM3"), PortSpec("B", "")], auto_open=True)
        check("a Juno stick is a hub before it says a word", app._known_hub("a"))
        check("the same stick can't be added twice",
              "already used" in (app.add_hub(JUNO_PATH).get("error") or ""))
        close(app)


def test_restart_reopens_open_panes(tmp: Path) -> None:
    print("restart reopens previously open ports")
    PORTS.clear()
    PORTS.update({"COM_A": FakeHub(GALILEO), "COM_B": FakeHub(None), "COM_C": FakeHub(JUNO)})
    path = tmp / "restart.db"
    store = Store(path)
    app = App([PortSpec("A", "COM_A"), PortSpec("B", "COM_B")], auto_open=False, store=store)
    app.open_pane("a")
    added = app.add_hub("COM_C")
    check("added hub c is open while b stays closed",
          added.get("ok") and app.panes["a"].worker.is_open
          and not app.panes["b"].worker.is_open and app.panes["c"].worker.is_open, added)
    fired = []
    app.supervised = True
    app._restart_cb = lambda: fired.append(True)
    ok, code, _ = app.request_restart()
    check("request_restart succeeds", ok and code == 200 and len(fired) == 1)
    close(app)
    store.close()

    # First startup after restart (with auto_open=False, like no CLI ports): a and c reopen, b stays closed
    store = Store(path)
    app2 = App([PortSpec("A", ""), PortSpec("B", "")], auto_open=False, store=store)
    check("open panes reopen across restart",
          app2.panes["a"].worker.is_open and not app2.panes["b"].worker.is_open
          and app2.panes["c"].worker.is_open,
          {k: p.worker.is_open for k, p in app2.panes.items()})
    close(app2)
    store.close()

    # Next cold start (no request_restart): one-shot setting was consumed, nothing auto-opens
    store = Store(path)
    app3 = App([PortSpec("A", ""), PortSpec("B", "")], auto_open=False, store=store)
    check("cold start stays closed after one-shot consumed",
          not any(p.worker.is_open for p in app3.panes.values()),
          {k: p.worker.is_open for k, p in app3.panes.items()})
    close(app3)
    store.close()


ORIGINAL_MAKE = serial_link._make_serial


def main() -> int:
    test_windows_names()
    serial_link._make_serial = make_port        # from here on every port is a FakeHub
    test_windows_clash()
    # the ports here are made up: do not look them up on this PC
    with mock.patch.object(serial_link, "port_id", lambda p: (p or "").casefold()), \
            mock.patch.object(serial_link, "usb_board", lambda p: None), \
            mock.patch.object(app_mod, "available_ports", lambda: []), \
            tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        tmp = Path(folder)
        for test in (lambda: test_two_hubs(tmp), test_routing_rules,
                     lambda: test_board_from_hub(tmp), lambda: test_picture_not_shown(tmp),
                     test_report_is_no_tap, test_single_hub,
                     lambda: test_add_hubs(tmp), lambda: test_rename(tmp),
                     lambda: test_promote(tmp),
                     lambda: test_restart_reopens_open_panes(tmp)):
            test()
    print("\n" + ("ALL PASS" if not FAILED else "FAILED: " + ", ".join(FAILED)))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
