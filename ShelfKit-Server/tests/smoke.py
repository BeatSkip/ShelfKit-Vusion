#!/usr/bin/env python3
"""Smoke test for the server: the paths a page actually uses.

    python ShelfKit-Server/tests/smoke.py

No pytest, no hardware: the two serial ports are fakes that answer the hub's `P`
with `PONG` and every `S` frame with `SENT … ok`, so an image push, a service
label and a firmware transfer all run their real code. It covers what broke
before and would break silently otherwise:

* a service label being drawn, rendered and pushed as an image,
* an ordinary image push,
* settings coming back after a restart.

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

SERVER = Path(__file__).resolve().parents[1]
REPO = SERVER.parent
sys.path.insert(0, str(SERVER))

from shelfkit import firmware, hubhost, serial_link, store as store_mod, webapp  # noqa: E402
from shelfkit.app import App  # noqa: E402
from shelfkit.serial_link import PortSpec  # noqa: E402

FAILED: list[str] = []
RAW_IMAGE_FRAMES = 404      # two 5,624-byte planes at 28 bytes per frame, uncompressed


def planes_from(frames):
    """Rebuild (bw, red) from one transfer's DATA payloads, as the tag would."""
    from shelfkit import eco
    planes, zbuf = {}, {}
    for f in frames:
        if f[0] == hubhost.OP_CHUNK:
            planes.setdefault(f[1], bytearray()).extend(f[4:])
        elif f[0] == hubhost.OP_ZCHUNK:
            zbuf.setdefault(f[1], bytearray()).extend(f[4:])
        elif f[0] == hubhost.OP_ZEND:
            n = f[2] | (f[3] << 8)
            assert n == len(zbuf[f[1]]) <= hubhost.ECO_MAX
            planes[f[1]] = bytearray(eco.decode(bytes(zbuf[f[1]])))
    return bytes(planes.get(0, b"")), bytes(planes.get(1, b""))


def check(name: str, ok: bool, detail=None) -> None:
    if ok:
        print(f"  PASS {name}")
        return
    FAILED.append(name)
    print(f"  FAIL {name}" + (f"  <<< {detail}" if detail is not None else ""))


class FakePort:
    """A hub that answers like the firmware does."""

    def __init__(self) -> None:
        self.frames: list[bytes] = []   # DATA payloads, one entry per frame
        self._open = False
        self._dtr = False
        self._rts = False
        self.buf = bytearray()
        self.written: list[str] = []
        self.panel: list[bytes] = []    # IMG messages the hub's own panel received
        self.hex_lines: list[str] = []  # what a bootloader flash wrote
        self.booted = False             # ... and whether it then sent R
        self.windows: list[list[bytes]] = []    # N lines: the inner DATA payloads
        self.mc: list[bytes] = []       # M lines: what went to the group
        self.mc_missing: set[int] = set()   # chunks the "tag" reports missing after STATUS
        self.mc_chunks = 0
        self.baudrate = 115200          # what SerialWorker set on the port
        self.hub_baud = 115200          # what the simulated hub UART is running at
        self.drop_fast = False          # simulate an adapter that drops bytes at 460800

    @property
    def is_open(self) -> bool:
        return self._open

    def open(self) -> None:
        self._open = True

    def close(self) -> None:
        self._open = False

    @property
    def dtr(self) -> bool:
        return self._dtr

    @dtr.setter
    def dtr(self, value) -> None:
        self._dtr = bool(value)

    @property
    def rts(self) -> bool:
        return self._rts

    @rts.setter
    def rts(self, value) -> None:
        self._rts = bool(value)

    @property
    def in_waiting(self) -> int:
        return len(self.buf)

    def read(self, n: int = 1) -> bytes:
        if not self.buf:
            time.sleep(0.002)
            return b""
        out = bytes(self.buf[:n])
        del self.buf[:n]
        return out

    def feed(self, text: str) -> None:
        self.buf += text.encode("latin-1")

    def write(self, data) -> int:
        if self.baudrate != self.hub_baud or (self.drop_fast and self.baudrate > 115200):
            return len(data)            # baud mismatch / bad bridge: hub hears garbage
        line = bytes(data).decode("latin-1").strip()
        self.written.append(line)
        if line == "P":
            self.feed("PONG\r\n")
        elif line == "H4":
            self.feed("OK baud 460800\r\n")
            self.hub_baud = 460800
        elif line == "H1":
            self.feed("OK baud 115200\r\n")
            self.hub_baud = 115200
        elif line == "?":                       # the mask-ROM bootloader's banner
            self.feed("AX8052 Bootloader V1.1 Checksum 0xA7D2\r\n")
        elif line == "K":
            self.feed("OK\r\n")
        elif line == "R":
            self.booted = True
        elif line.startswith(":"):
            self.hex_lines.append(line)
        elif line.startswith("S"):
            frame = bytes.fromhex(line[1:])
            addr = frame[0] | (frame[1] << 8)
            self.feed(f"SENT {addr:04x} ok att=1\r\n")
            payload = frame[2:-1]
            self.frames.append(payload)
            if payload and payload[0] == 19:         # SM_OP_MC_STATUS: the tag's MISS report
                bitmap = bytearray((self.mc_chunks + 7) // 8)
                for i in self.mc_missing:
                    bitmap[i // 8] |= 1 << (i % 8)
                report = bytes([self.mc_chunks & 0xFF, self.mc_chunks >> 8, 128]) + bitmap
                self.feed(f"DATA src={addr:04x} seq=1b rssi=-30 miss={report.hex()}\r\n")
            if payload and payload[0] == 9:          # a flash read-back request
                start = payload[1] | (payload[2] << 8) | (payload[3] << 16)
                length = payload[4] | (payload[5] << 8)
                self.stream(addr, start, length)
        elif line.startswith("D"):
            # an image message for the hub's own panel: checksum must add up to 0
            raw = bytes.fromhex(line[1:])
            if sum(raw) & 0xFF:
                self.feed("ERR chk\r\n")
            else:
                self.panel.append(raw[:-1])
                self.feed("OK img\r\n")
        elif line.startswith("F"):
            self.feed(f"OK radio {int(line[1:], 16)}\r\n")
        elif line[:1] in ("N", "M"):
            raw = bytes.fromhex(line[1:])
            if sum(raw) & 0xFF:
                self.feed("ERR chk\r\n")
                return len(data)
            addr = raw[0] | (raw[1] << 8)
            off, count, inner = 3, raw[2], []
            for _ in range(count):
                ln = raw[off]
                inner.append(raw[off + 3: off + 1 + ln])     # past the window header
                off += 1 + ln
            if line[0] == "N":
                self.windows.append(inner)
                self.frames.extend(inner)
                self.feed(f"SENT {addr:04x} ok att=1 win={count}\r\n")
            else:
                self.mc.extend(inner)
                self.feed(f"SENT {addr:04x} ok att=1\r\n")
        elif line.startswith("B"):
            # a batch: address, count, then (length, payload) per frame - the same
            # walk the hub does, so the test catches a format the hub would reject
            raw = bytes.fromhex(line[1:])
            addr = raw[0] | (raw[1] << 8)
            off, count = 3, raw[2]
            for _ in range(count):
                ln = raw[off]
                self.frames.append(raw[off + 1: off + 1 + ln])
                off += 1 + ln
            self.feed(f"SENT {addr:04x} ok att=1\r\n")
        return len(data)

    def stream(self, addr: int, start: int, length: int) -> None:
        """What the tag would send back: 26 bytes per DATA frame."""
        for offset in range(0, length, 26):
            chunk = bytes(FLASH[start + offset:start + offset + min(26, length - offset)])
            header = bytes([(start + offset) & 0xFF, ((start + offset) >> 8) & 0xFF,
                            ((start + offset) >> 16) & 0xFF, len(chunk)])
            self.feed(f"DATA src={addr:04x} seq=1a rssi=-30 flash={(header + chunk).hex()}\r\n")

    def flush(self) -> None:
        pass


FLASH = bytearray(b"\xff" * 0x3000)          # what the "tag" will read back
IDENTITY = bytearray(b"\xff" * 10)
IDENTITY[0:4] = b"SKID"
IDENTITY[4] = 1
IDENTITY[5] = 1
IDENTITY[6] = 0x2A
IDENTITY[7] = 0x01
_crc = firmware.crc16(IDENTITY[:8])
IDENTITY[8] = _crc & 0xFF
IDENTITY[9] = _crc >> 8
FLASH[0x1000:0x100A] = IDENTITY

PORTS: dict[str, FakePort] = {}
serial_link._make_serial = lambda spec: PORTS.setdefault(spec.port, FakePort())


def boot(db: Path, auto_open: bool = True):
    store = store_mod.Store(db)
    app = App([PortSpec("hub", "SMOKE1"), PortSpec("tag", "SMOKE2")], auto_open, store=store)
    server = webapp.make_server(app, "127.0.0.1", 0)
    threading.Thread(target=server.serve_forever, kwargs={"poll_interval": 0.05},
                     daemon=True).start()
    return app, store, server, f"http://127.0.0.1:{server.server_address[1]}"


def main() -> int:
    tmp = Path(tempfile.mkdtemp(prefix="shelfkit-smoke-"))
    db = tmp / "state.db"
    app, store, server, base = boot(db)

    def get(path: str) -> dict:
        return json.loads(urllib.request.urlopen(base + path, timeout=20).read())

    def post(path: str, body: dict | None = None) -> dict:
        request = urllib.request.Request(
            base + path, data=json.dumps(body or {}).encode(),
            headers={"Content-Type": "application/json"}, method="POST")
        return json.loads(urllib.request.urlopen(request, timeout=60).read())

    def job_state(job_id):
        for job in get("/api/state")["queue"]:
            if job["id"] == job_id:
                return job["state"]
        return None

    def wait_job(job_id, target: str = "done", timeout: float = 60.0) -> bool:
        """A queued command runs when its tag polls, so the test polls for it."""
        end = time.time() + timeout
        while time.time() < end:
            if job_state(job_id) == target:
                return True
            PORTS["SMOKE1"].feed("POLL src=0100 seq=02 rssi=-30 up=13s att=1 hubrssi=-33 vdd=0300\r\n")
            time.sleep(0.2)
        return False

    def wait_idle(timeout: float = 40.0) -> bool:
        end = time.time() + timeout
        while time.time() < end:
            if not get("/api/state")["sending"]:
                return True
            time.sleep(0.05)
        return False

    try:
        # the heartbeat: the hub is asked P as its port opens, without any tag polling
        def hub_heartbeat():
            return next(p for p in get("/api/state")["panes"] if p["key"] == "hub")["heartbeat"]
        end = time.time() + 5
        while time.time() < end and hub_heartbeat().get("state") != "ok":
            time.sleep(0.1)
        hb = hub_heartbeat()
        check("the hub is sent a heartbeat when its port opens", hb.get("state") == "ok"
              and "P" in PORTS["SMOKE1"].written and hb.get("ms") is not None, hb)
        check("the tag's debug port is never sent one", "P" not in PORTS["SMOKE2"].written,
              PORTS["SMOKE2"].written)
        real_write = PORTS["SMOKE1"].write
        PORTS["SMOKE1"].write = lambda data: (None if bytes(data).strip() == b"P"
                                              else real_write(data))
        post("/api/pane/hub/heartbeat")
        hb = hub_heartbeat()
        check("a hub that does not answer shows as such", hb.get("state") == "fail", hb)
        check("... in the event log too", any("hub" in row and "does not answer" in str(row)
                                              for row in app.events(0)), app.events(0)[-3:])
        PORTS["SMOKE1"].write = real_write
        post("/api/pane/hub/heartbeat")
        check("and answering again once it does", hub_heartbeat().get("state") == "ok")

        # the hub's boot banner is what state() and the push read capabilities from
        PORTS["SMOKE1"].feed("*** ShelfKit hub, node 0001 net 5a dump=1 batch=1 show=1\r\n")
        PORTS["SMOKE1"].feed("POLL src=0100 seq=01 rssi=-30 up=12s att=1 hubrssi=-33 vdd=0300\r\n")
        time.sleep(0.2)
        check("a poll makes a tag appear", [a for a, _ in get("/api/state")["tags"]] == [0x100])
        check("the poll reports 3.00 V",
              get("/api/state")["tag_info"]["256"]["vdd"]["volts"] == 3.0,
              get("/api/state")["tag_info"]["256"].get("vdd"))

        # every poll's voltage is kept and can be read back for the chart
        PORTS["SMOKE1"].feed("POLL src=0100 seq=02 rssi=-30 up=72s att=1 hubrssi=-33 vdd=0300\r\n")
        time.sleep(0.2)
        history = get("/api/voltage?tag=0100&since=0")
        check("both readings are in the voltage history",
              history["count"] == 2 and [p[1] for p in history["points"]] == [3.0, 3.0], history)
        # the Diagnostics screen: one tag's own log, oldest first, and its script
        mine = get("/api/events?tag=0100&limit=50")
        check("a tag's own log holds only its events, oldest first",
              mine["hex_id"] == "0100" and len(mine["events"]) >= 2
              and all(row[2] == "0100" for row in mine["events"])
              and [row[0] for row in mine["events"]] == sorted(row[0] for row in mine["events"]),
              mine["events"][-3:])
        check("an unknown tag has an empty log", get("/api/events?tag=0FFF")["events"] == [])
        with urllib.request.urlopen(base + "/diag.js") as response:
            check("the Diagnostics script is served", b"renderDiag" in response.read())
        try:
            get("/api/voltage?tag=zz")
            refused = False
        except urllib.error.HTTPError as err:
            refused = err.code == 400
        check("a bad tag id is refused", refused)

        # archiving a power measurement keeps its readings and starts a new one
        runs = get("/api/power-runs?tag=0100")
        check("no archived measurement yet", runs["runs"] == [] and runs["current_since"] == 0, runs)
        archived = post("/api/power-runs", {"tag": "0100", "reason": "battery", "note": "CR2450 #2"})
        check("the measurement is archived", archived.get("ok") is True
              and len(archived["runs"]) == 1 and archived["current_since"] > 0, archived)
        run = get(f"/api/power-runs?id={archived['id']}")
        check("the archive holds its readings and stats",
              len(run["points"]) == 2 and run["stats"]["count"] == 2
              and run["reason"] == "battery" and run["note"] == "CR2450 #2", run)
        try:
            post("/api/power-runs", {"tag": "0100", "reason": "battery"})
            empty_refused = False
        except urllib.error.HTTPError as err:
            empty_refused = err.code == 400
        check("an empty measurement is not archived", empty_refused)
        PORTS["SMOKE1"].feed("POLL src=0100 seq=03 rssi=-30 up=90s att=1 hubrssi=-33 vdd=0300\r\n")
        time.sleep(0.2)
        since = get("/api/power-runs?tag=0100")["current_since"]
        check("the new measurement has only the new reading",
              get(f"/api/voltage?tag=0100&since={since}")["count"] == 1)
        deleted = post("/api/power-runs/delete", {"id": archived["id"]})
        check("an archive can be deleted", deleted.get("ok") is True
              and deleted["runs"] == [] and deleted["current_since"] == 0, deleted)

        # which firmware ran when: every report is kept, with the tag's uptime, and each
        # change of version is an install the readings after it are tagged with
        PORTS["SMOKE1"].feed("POLL src=0100 seq=04 rssi=-30 up=1s att=1 hubrssi=-33 vdd=0300"
                             " fw=1.1.0-46 avg=14000uA life=1d\r\n")
        time.sleep(0.2)
        PORTS["SMOKE1"].feed("POLL src=0100 seq=05 rssi=-30 up=3600s att=1 hubrssi=-33 vdd=0300"
                             " fw=1.1.0-46 avg=40uA life=645d\r\n")
        time.sleep(0.2)
        PORTS["SMOKE1"].feed("POLL src=0100 seq=06 rssi=-30 up=2s att=1 hubrssi=-33 vdd=0300"
                             " fw=1.1.0-49 avg=14000uA life=1d\r\n")
        PORTS["SMOKE1"].feed("POLL src=0100 seq=07 rssi=-30 up=130s att=1 hubrssi=-33 vdd=0300\r\n")
        time.sleep(0.3)
        fwh = get("/api/fw-history?tag=0100")
        check("every firmware report is kept with its uptime",
              [r[1:] for r in fwh["reports"]] == [["1.1.0-46", 14000, 1], ["1.1.0-46", 40, 3600],
                                                  ["1.1.0-49", 14000, 2]], fwh)
        check("a change of version is an install",
              [i[1:] for i in fwh["installs"]] == [["1.1.0-46", None], ["1.1.0-49", "1.1.0-46"]],
              fwh)
        check("the install is in the tag's log",
              any(row[3] == "installed" and row[4] == "1.1.0-46 -> 1.1.0-49"
                  for row in get("/api/events?tag=0100&limit=50")["events"]))
        spans = get("/api/voltage?tag=0100&since=0")["firmware"]
        check("readings carry the firmware they were taken under",
              [(s["version"], s["count"]) for s in spans] == [(None, 3), ("1.1.0-46", 2),
                                                              ("1.1.0-49", 2)], spans)
        check("the plot gets the installs with the measurements",
              len(get("/api/power-runs?tag=0100")["installs"]) == 2)
        PORTS["SMOKE1"].feed("POLL src=0100 seq=08 rssi=-30 up=900s att=1 hubrssi=-33 vdd=0300"
                             " fw=1.1.0-49 avg=60uA life=430d img=1/146\r\n")
        time.sleep(0.2)
        check("a tap report names how the last refresh went",
              any(row[3] == "firmware" and row[4].endswith("last refresh done in 14.6 s")
                  for row in get("/api/events?tag=0100&limit=50")["events"]))
        # the follow-up that repeats the same tap, and a duplicate frame, count once
        PORTS["SMOKE1"].feed("POLL src=0100 seq=09 rssi=-30 up=905s att=1 hubrssi=-33 vdd=0300"
                             " fw=1.1.0-49 avg=60uA life=430d img=1/146\r\n")
        PORTS["SMOKE1"].feed("POLL src=0100 seq=09 rssi=-30 dup up=905s att=1 hubrssi=-33"
                             " vdd=0300 fw=1.1.0-49 avg=60uA life=430d img=1/146\r\n")
        time.sleep(0.3)
        taps = [row for row in get("/api/events?tag=0100&limit=100")["events"] if row[3] == "tap"]
        # seq 05 (up an hour) and 08 are taps; 04 and 06 are boot reports, 09 the same tap
        check("the tag's NFC taps are recognised in its polls", len(taps) == 2, taps)

        image = str((REPO / "Resources" / "polyform-eink.png").resolve())

        # a service label: drawn, rendered, pushed wirelessly
        post("/api/tags/0100", {"alias": "S03-P4", "notes": "dev note"})
        label = post("/api/tags/0100/service", {})["result"]
        check("service label queued", label.get("ok") is True and label.get("queued"), label)
        check("the queue delivered it on the poll", wait_job(label["queued"]), label)
        # The whole point of pre-rendering: the frames must exist against the job
        # before the tag ever polls, so nothing is rendered after the poll.
        job = next(j for j in app.queue if j["kind"] == "service")
        staged = job["params"].get("staged")
        check("the frames were pre-rendered at enqueue", staged is not None, job.get("state"))
        label_frames = list(staged[0])
        check("the label went out compressed",
              len(label_frames) < RAW_IMAGE_FRAMES / 5
              and any(f[0] == hubhost.OP_ZEND for f in label_frames), len(label_frames))
        check("every staged frame reached the hub",
              PORTS["SMOKE1"].frames[-len(label_frames):] == [bytes(f) for f in label_frames])
        from shelfkit import preview as _pv
        want = _pv.render(str(SERVER / "data" / "service" / "service-0100.png"), "stretch", "threshold")
        check("the compressed label decodes to the rendered planes",
              planes_from(label_frames) == (bytes(want.bw), bytes(want.red)))
        raw = list(hubhost.image_messages(want.bw, want.red, compress=False))
        check("uncompressed is still 404 frames", len(raw) == RAW_IMAGE_FRAMES, len(raw))

        # an ordinary image push
        before = len(PORTS["SMOKE1"].frames)
        check("the hub advertises batching", app.hub_capabilities().get("batch") is True,
              app.hub_capabilities())
        # ── batched DATA line (format only: the fake hub below does not advertise
        #    batch=1, so the push itself still goes out one frame at a time) ──
        line = hubhost.build_batch_line(0x1234, [b"\x01", b"\x02" + b"\x00" * 30])
        raw = bytes.fromhex(line[1:])
        check("batch line is a B line", line[0] == "B")
        check("batch line checksum", (sum(raw) & 0xFF) == 0)
        check("batch line carries addr and count",
              raw[0] == 0x34 and raw[1] == 0x12 and raw[2] == 2)
        check("batch line length byte", raw[3] == 1 and raw[4] == 1 and raw[5] == 31)

        check("send accepted",
              app.send(0x100, fit="contain", dither="bayer4", image_path=image) is True)
        check("the push finished", wait_idle())
        sent = PORTS["SMOKE1"].frames[before:]
        img = _pv.render(image, "contain", "bayer4")
        check("the push decodes to the rendered image",
              planes_from(sent) == (bytes(img.bw), bytes(img.red)), len(sent))

        # two raw transfers (a dithered photo, 404 frames each) queued at once: a heavy
        # transfer runs alone - interleaving it would keep both tags' receivers on for both
        # transfers - and the second follows as soon as the first is done.
        eco_max, hubhost.ECO_MAX = hubhost.ECO_MAX, 0
        first = app.enqueue("image", 0x0100, "alt-first", path=image,
                            fit="stretch", dither="threshold")
        second = app.enqueue("image", 0x0101, "alt-second", path=image,
                             fit="stretch", dither="threshold")
        check("both transfers queued", first.get("ok") is True and second.get("ok") is True,
              [first, second])
        for _ in range(600):
            PORTS["SMOKE1"].feed("POLL src=0100 seq=05 rssi=-30 up=13s att=1 hubrssi=-33 vdd=0300\r\n")
            PORTS["SMOKE1"].feed("POLL src=0101 seq=06 rssi=-30 up=13s att=1 hubrssi=-33 vdd=0300\r\n")
            if (job_state(first["queued"]) == "done"
                    and job_state(second["queued"]) == "done"):
                break
            time.sleep(0.1)
        check("the first transfer finished", job_state(first["queued"]) == "done",
              job_state(first["queued"]))
        check("the second finished too", job_state(second["queued"]) == "done",
              job_state(second["queued"]))
        flat = []
        for item in app.panes[app.hub_key()].since(0):
            flat.extend([item] if isinstance(item, str) else [str(x) for x in item])
        hub_log = "\n".join(flat)
        check("a heavy transfer ran alone", "joins" not in hub_log, hub_log[-300:])
        hubhost.ECO_MAX = eco_max

        # two compressed labels: the second joins while the first waits out its BEGIN
        mark = app.panes[app.hub_key()].seq
        first = app.enqueue("image", 0x0100, "join-first", path=image,
                            fit="stretch", dither="threshold")
        second = app.enqueue("image", 0x0101, "join-second", path=image,
                             fit="stretch", dither="threshold")
        for _ in range(300):
            PORTS["SMOKE1"].feed("POLL src=0100 seq=07 rssi=-30 up=13s att=1 hubrssi=-33 vdd=0300\r\n")
            PORTS["SMOKE1"].feed("POLL src=0101 seq=08 rssi=-30 up=13s att=1 hubrssi=-33 vdd=0300\r\n")
            if (job_state(first["queued"]) == "done"
                    and job_state(second["queued"]) == "done"):
                break
            time.sleep(0.1)
        check("both compressed labels were delivered",
              job_state(first["queued"]) == "done" and job_state(second["queued"]) == "done",
              [job_state(first["queued"]), job_state(second["queued"])])
        joined_log = "\n".join(str(x[3]) for x in app.panes[app.hub_key()].log if x[0] > mark)
        check("the second label joined the running transfer", "joins" in joined_log,
              joined_log[-400:])
        check("the joined tag's push is recorded", app.tag_push.get(0x0101) is not None,
              app.tag_push.get(0x0101))
        check("air time is booked", app.airtime()["last_hour_s"] > 0, app.airtime())

        # the flash read-back: request, collect from the pane log, save, serve
        result = post("/api/tags/0100/read", {})["result"]
        check("flash read queued", result.get("ok") is True and result.get("queued"), result)
        check("the queue delivered the read", wait_job(result["queued"]), result)
        end = time.time() + 60
        while time.time() < end and get("/api/state")["dump"].get("active"):
            time.sleep(0.05)
        dump = get("/api/state")["dump"]
        check("flash read finished", dump.get("ok") is True, dump)
        notes = "\n".join(dump.get("summary") or [])
        check("the identity came back over the air", "id 0x012A (assigned)" in notes, notes)
        check("the reserved sector is reported", "reserved sector: blank" in notes, notes)
        body = urllib.request.urlopen(base + "/api/dump.bin", timeout=30).read()
        check("the dump downloads and holds the record",
              len(body) == 0x3000 and body[0x1000:0x100A] == IDENTITY,
              [len(body), body[0x1000:0x100A].hex()])

        # the check-in interval: queued like any command, one DATA frame, kept per tag
        bad = post("/api/tags/0100/interval", {"seconds": 45})["result"]
        check("an interval that is not offered is refused", bad.get("ok") is False, bad)
        result = post("/api/tags/0100/interval", {"seconds": 1800})["result"]
        check("interval change queued", result.get("ok") is True and result.get("queued"), result)
        info = get("/api/state")["tag_info"][str(0x100)]
        check("the queued interval shows as pending",
              info.get("poll_pending_s") == 1800 or info.get("poll_s") == 1800, info)
        check("the queue delivered the interval", wait_job(result["queued"]), result)
        check("it went out as SM_OP_SET_POLL, seconds little endian",
              bytes([13, 0x08, 0x07]) in PORTS["SMOKE1"].frames,
              [f.hex() for f in PORTS["SMOKE1"].frames[-3:]])
        info = get("/api/state")["tag_info"][str(0x100)]
        check("the acknowledged interval is kept for the tag",
              info.get("poll_s") == 1800 and info.get("poll_pending_s") is None, info)
        check("and it is in the database",
              next(r for r in app.store.tags() if r["hex_id"] == "0100").get("poll_s") == 1800)

        # the power mode: refused for firmware that does not know it, then like the interval
        saved_fw = app.tag_fw.pop(0x100, None)
        bad = post("/api/tags/0100/rail", {"mode": "off"})["result"]
        check("a power mode for a tag of unknown firmware is refused",
              bad.get("ok") is False and "not known" in bad.get("error", ""), bad)
        app.tag_fw[0x100] = {"version": "1.1.0", "build": 61, "avg_ua": 0, "life_days": 0,
                             "at": time.time()}
        bad = post("/api/tags/0100/rail", {"mode": "off"})["result"]
        check("a power mode for 1.1.0-61 is refused", bad.get("ok") is False
              and "1.1.0-62" in bad.get("error", ""), bad)
        bad = post("/api/tags/0100/rail", {"mode": "sideways"})["result"]
        check("an unknown power mode is refused", bad.get("ok") is False, bad)
        app.tag_fw[0x100] = {"version": "1.1.0", "build": 62, "avg_ua": 0, "life_days": 0,
                             "at": time.time()}
        info = get("/api/state")["tag_info"][str(0x100)]
        check("the inspector learns the tag can switch", info.get("rail_supported") is True
              and info.get("rail_off") is None, info)
        result = post("/api/tags/0100/rail", {"mode": "off"})["result"]
        check("battery saver queued", result.get("ok") is True and result.get("queued"), result)
        check("the queue delivered the power mode", wait_job(result["queued"]), result)
        check("it went out as SM_OP_SET_RAIL off", bytes([15, 1]) in PORTS["SMOKE1"].frames,
              [f.hex() for f in PORTS["SMOKE1"].frames[-3:]])
        info = get("/api/state")["tag_info"][str(0x100)]
        check("the acknowledged power mode is kept for the tag",
              info.get("rail_off") == 1 and info.get("rail_pending") is None, info)
        check("and it is in the database",
              next(r for r in app.store.tags() if r["hex_id"] == "0100").get("rail_off") == 1)
        result = post("/api/tags/0100/rail", {"mode": "hold"})["result"]
        check("and back to NFC tap", result.get("ok") is True and wait_job(result["queued"])
              and bytes([15, 0]) in PORTS["SMOKE1"].frames
              and get("/api/state")["tag_info"][str(0x100)].get("rail_off") == 0, result)
        if saved_fw is not None:
            app.tag_fw[0x100] = saved_fw
        else:
            app.tag_fw.pop(0x100, None)

        # ── 1.1.0-63: radio profiles, windowed 128-byte chunks, multicast ──
        hub = PORTS["SMOKE1"]

        def _until(pred, secs=3.0):
            end = time.time() + secs
            while time.time() < end:
                if pred():
                    return True
                time.sleep(0.05)
            return False

        hub.feed("*** ShelfKit hub, node 0001 net 5a dump=1 batch=1 show=1 win=1 mc=1 radio=0\r\n")
        time.sleep(0.3)
        saved_fw = app.tag_fw.get(0x100)
        app.tag_fw[0x100] = {"version": "1.1.0", "build": 63, "avg_ua": 0, "life_days": 0,
                             "at": time.time()}
        caps = get("/api/state")["hub_caps"]
        check("the hub banner's win/mc/radio are read", caps.get("win") is True
              and caps.get("mc") is True and caps.get("radio") == 0, caps)
        hub.feed("POLL src=0100 seq=09 rssi=-30 up=20s att=1 hubrssi=-33 vdd=0300 "
                 "radio=2 pf=03\r\n")
        time.sleep(0.3)
        info = get("/api/state")["tag_info"][str(0x100)]
        check("a poll's radio/pf fields reach the inspector", info.get("radio") == 2
              and info.get("rail_off") == 1 and info.get("radio_fallback") is True, info)
        bad = post("/api/tags/0100/radio", {"profile": 9})["result"]
        check("an unknown radio profile is refused", bad.get("ok") is False, bad)
        result = post("/api/tags/0100/radio", {"profile": 3})["result"]
        check("a radio profile is queued and delivered", result.get("ok") is True
              and wait_job(result["queued"]) and bytes([16, 3]) in hub.frames, result)
        check("and stored", next(r for r in app.store.tags()
                                 if r["hex_id"] == "0100").get("radio") == 3)
        moved = post("/api/radio/move", {"profile": 1})["result"]
        check("move-all queues the 1.1.0-63 tags", "0100" in moved.get("queued", []), moved)
        app.queue = [j for j in app.queue if j["kind"] != "radio"]

        # the hub's own profile, from Settings
        hub.written.clear()
        post("/api/prefs", {"hub_radio": 1})
        check("the hub is told its radio profile", _until(lambda: "F01" in hub.written, 5.0),
              hub.written[-5:])
        check("and the airtime budget follows it", _until(
            lambda: get("/api/state")["airtime"].get("budget_s") == 360.0, 3.0),
            get("/api/state")["airtime"])
        post("/api/prefs", {"hub_radio": 0})
        _until(lambda: "F00" in hub.written, 5.0)

        # an image push to a big tag: N windows of 128-byte chunks
        hub.windows.clear()
        pend = app.enqueue("image", 0x0100, "big", path=image, fit="contain", dither="threshold")
        check("an image to a 1.1.0-63 tag goes out in windows",
              wait_job(pend["queued"]) and hub.windows, len(hub.windows))
        sizes = [len(f) for w in hub.windows for f in w]
        check("with frames over the old 32-byte limit, never over 136",
              max(sizes, default=0) > 32 and max(sizes) <= 136, sizes[:10])
        check("and at most 1100 bytes per window line",
              all(sum(len(f) + 3 for f in w) <= 1100 for w in hub.windows))

        # a multicast update: JOIN at the check-in, the broadcast, a repair
        # board ids (shelfboard.h): an image must carry the tag's id, or none is sent
        def marked(board):
            body = bytearray(bytes([0x02, 0x00, 0x10]) + bytes(range(256)) * 4)
            if board is not None:
                body[16:22] = b"SKBD" + bytes([board, board ^ 0xFF])
            return bytes(body)
        fw_bin = tmp / "mc.bin"
        fw_bin.write_bytes(marked(None))
        refused = post("/api/firmware/multicast", {"tags": ["0100"], "path": str(fw_bin)})["result"]
        check("an image without a board id is refused",
              refused.get("ok") is False and "no board id" in str(refused.get("skipped")), refused)
        hub.feed("POLL src=0100 seq=0a rssi=-30 up=21s att=1 hubrssi=-33 vdd=0300 board=11\r\n")
        check("the poll's board id is recorded",
              _until(lambda: app.tag_meta.get(0x100, {}).get("board") == 0x11, 3.0)
              and get("/api/state")["tag_info"]["256"]["board_name"] == "Europa", app.tag_meta.get(0x100))
        fw_bin.write_bytes(marked(0x12))
        refused = post("/api/firmware/multicast", {"tags": ["0100"], "path": str(fw_bin)})["result"]
        check("an image for another board is refused (multicast)",
              refused.get("ok") is False and "for Io" in str(refused.get("skipped")), refused)
        refused = app.flash_firmware(0x100, str(fw_bin))
        check("an image for another board is refused (unicast)",
              refused.get("ok") is False and "for Io" in refused.get("error", ""), refused)
        fw_bin.write_bytes(marked(0x11))
        app.MC_MAX_DELAY_S = 8.0
        hub.mc.clear()
        hub.mc_chunks = (3 + 1024 + 127) // 128
        hub.mc_missing = {1, hub.mc_chunks - 1}
        started = post("/api/firmware/multicast", {"tags": ["0100"], "path": str(fw_bin)})["result"]
        check("a multicast update starts", started.get("ok") is True
              and started.get("targets") == ["0100"], started)
        join = next((j["id"] for j in get("/api/state")["queue"] if j["kind"] == "mcjoin"), None)
        check("the join is delivered at the check-in", join is not None and wait_job(join)
              and any(f[:2] == bytes([17, 1]) for f in hub.frames), join)
        check("the image is broadcast to the group", _until(
            lambda: len([f for f in hub.mc if f[:1] == bytes([5])]) == hub.mc_chunks, 20.0),
            len(hub.mc))
        check("then DONE", _until(lambda: bytes([18]) in hub.mc, 5.0))
        _until(lambda: any(j["kind"] == "mcrepair" for j in get("/api/state")["queue"]), 5.0)
        repair = next((j["id"] for j in get("/api/state")["queue"] if j["kind"] == "mcrepair"), None)
        hub.frames.clear()
        check("the repair runs at the next check-in", repair is not None and wait_job(repair))
        offsets = [f[1] | (f[2] << 8) for f in hub.frames if f[:1] == bytes([5])]
        check("only the missing chunks are sent again, then END",
              offsets == [128, 128 * (hub.mc_chunks - 1)] and bytes([6]) in hub.frames, offsets)
        check("the multicast reports the tag installed",
              get("/api/state")["multicast"]["targets"].get("0100") == "installed",
              get("/api/state")["multicast"])
        # the battery under load (hourly extended poll) and a settled level
        taps = []
        real_is_tap = app._is_tap
        app._is_tap = lambda *a, **k: taps.append(real_is_tap(*a, **k)) or taps[-1]
        app.tag_push.pop(0x100, None)
        app._vdd_hist.pop(0x100, None)
        ext = ("POLL src=0100 seq={seq} rssi=-30 up={up}s att=1 hubrssi=-33 vdd={vdd} "
               "fw=1.1.0-63 avg=20uA life=900d img=1/150 radio=0 pf={pf} sag=0a temp=21 esag=ff\r\n")
        hub.feed(ext.format(seq="20", up=4000, vdd="0300", pf="00"))
        hub.feed(ext.format(seq="21", up=7600, vdd="02f0", pf="04"))
        _until(lambda: len(taps) >= 2, 3.0)
        check("the hourly report is no tap, a flagged tap is", taps[-2:] == [False, True], taps)
        app._is_tap = real_is_tap
        vdd = get("/api/state")["tag_info"][str(0x100)]["vdd"]
        check("the load fields reach the inspector", vdd.get("load", {}).get("sag_v") == 0.039
              and vdd["load"].get("temp_c") == 21 and vdd["load"].get("epd_sag_v") is None
              and abs(vdd["load"].get("r_ohm", 0) - 4.1) < 0.2, vdd)
        check("settled readings give the median level", vdd.get("settling") is False
              and vdd.get("raw") in (0x300, 0x2F0), vdd)
        hub.feed("POLL src=0100 seq=22 rssi=-30 up=1s att=1 hubrssi=-33 vdd=0280\r\n")
        time.sleep(0.3)
        vdd = get("/api/state")["tag_info"][str(0x100)]["vdd"]
        check("a reading right after a reset does not move the level",
              vdd.get("raw") != 0x280 and vdd.get("last") == 2.5, vdd)
        check("the load is stored with the reading", app.store._db.execute(
            "SELECT sag, temp FROM voltage WHERE hex_id='0100' AND sag IS NOT NULL "
            "ORDER BY at DESC LIMIT 1").fetchone() is not None)

        # ── auto-negotiated 4x hub UART speed (460800 baud) ──
        def hub_pane_state():
            return next(p for p in get("/api/state")["panes"] if p["key"] == "hub")

        hub.written.clear()
        hub.feed("*** ShelfKit hub, node 0001 net 5a dump=1 batch=1 show=0 "
                 "unarm=1 wait=1 bgshow=0 win=1 mc=1 radio=0 fastbaud=460800\r\n")
        check("hub banner fastbaud=460800 is parsed",
              _until(lambda: get("/api/state")["hub_caps"].get("fastbaud") == 460800, 3.0),
              get("/api/state")["hub_caps"])
        check("server auto-negotiates 460800 baud",
              _until(lambda: hub_pane_state().get("live_baud") == 460800, 5.0),
              hub_pane_state())
        check("hub status shows 460800 (auto) and H4 was sent",
              "460800" in hub_pane_state().get("status", "")
              and "H4" in hub.written, (hub_pane_state(), hub.written[-6:]))
        # simulate hub reset back to 115200 while server is at 460800: heartbeat recovers & re-upgrades
        hub.hub_baud = 115200
        hb = app.heartbeat("hub", "reset-recovery")
        check("heartbeat recovers from hub reset to 115200 and re-negotiates 460800",
              hb.get("state") == "ok" and app.panes["hub"].worker.live_baud == 460800
              and hub.hub_baud == 460800, (hb, app.panes["hub"].worker.live_baud, hub.hub_baud))
        # simulate server restart while hub is already at 460800
        app.panes["hub"].worker.set_baud(115200)
        hb2 = app.heartbeat("hub", "already-fast")
        check("heartbeat finds a hub already running at 460800",
              hb2.get("state") == "ok" and app.panes["hub"].worker.live_baud == 460800,
              (hb2, app.panes["hub"].worker.live_baud))
        # simulate a bridge that fails at 460800: falls back cleanly to 115200
        hub.hub_baud = 115200
        app.panes["hub"].worker.set_baud(115200)
        hub.drop_fast = True
        ok_fast = app.negotiate_hub_baud()
        check("a bridge that fails 460800 falls back cleanly to 115200",
              ok_fast is False and app.panes["hub"].worker.live_baud == 115200
              and "hub" in app._fastbaud_failed,
              (ok_fast, app.panes["hub"].worker.live_baud, app._fastbaud_failed))
        # restore normal 115200 banner for remaining tests
        hub.drop_fast = False
        hub.hub_baud = 115200
        app.panes["hub"].worker.set_baud(115200)
        app._fastbaud_failed.discard("hub")
        hub.feed("*** ShelfKit hub, node 0001 net 5a dump=1 batch=1 show=1\r\n")
        time.sleep(0.3)

        if saved_fw is not None:
            app.tag_fw[0x100] = saved_fw
        else:
            app.tag_fw.pop(0x100, None)

        # ── pre-arms: the tag only stays awake after a poll when the hub was told ──
        hub = PORTS["SMOKE1"]

        def wait_for(pred, secs=3.0):
            end = time.time() + secs
            while time.time() < end:
                if pred():
                    return True
                time.sleep(0.02)
            return False

        hub.written.clear()
        pend = app.enqueue("image", 0x0200, "prearm", path=image,
                           fit="stretch", dither="threshold")
        check("queueing a command pre-arms its tag", "Q0200" in hub.written, hub.written)
        check("a pre-arm the hub never answers is sent again",
              wait_for(lambda: hub.written.count("Q0200") >= 2, 3.0), hub.written)
        hub.written.clear()
        hub.feed("*** ShelfKit hub, node 0001 net 5a dump=1 batch=1 show=1\r\n")
        check("a reset hub gets its pre-arms back",
              wait_for(lambda: "Q0200" in hub.written), hub.written)
        # one command can be cancelled on its own, by its id
        other = app.enqueue("interval", 0x0201, "one of two", seconds=60)
        one = post("/api/queue/cancel", {"id": pend["queued"]})["result"]
        states = {j["id"]: j["state"] for j in get("/api/state")["queue"]}
        check("cancelling one command leaves the other queued",
              one.get("ok") is True and states.get(pend["queued"]) == "cancelled"
              and states.get(other["queued"]) == "pending", (one, states))
        check("a finished command cannot be cancelled again",
              post("/api/queue/cancel", {"id": pend["queued"]})["result"].get("ok") is False)
        app.cancel_queue()
        hub.written.clear()
        hub.feed("*** ShelfKit hub, node 0001 net 5a dump=1 batch=1 show=1\r\n")
        time.sleep(0.3)
        check("nothing pending, nothing re-armed", not any(w.startswith("Q") for w in hub.written),
              hub.written)

        # ── the hub's own panel lists the connected tags ──
        disp = app.hubdisp
        check("the hub display is off by default", disp.tick() is False and not hub.panel)
        disp.configure(enabled=True, min_interval_s=1, timeout_s=300, title="Test hub")
        check("the config persists",
              store.settings()["hub_display"]["title"] == "Test hub", store.settings())
        hub.feed("*** ShelfKit hub, node 0001 net 5a dump=1 batch=1 show=0 bgshow=0\r\n")
        wait_for(lambda: app.hub_capabilities().get("show") is False, 3.0)
        check("a hub built without its panel is left alone",
              disp.tick() is False and not hub.panel and "show=0" in (disp.last_result or ""),
              disp.last_result)
        hub.feed("*** ShelfKit hub, node 0001 net 5a dump=1 batch=1 show=1\r\n")
        wait_for(lambda: app.hub_capabilities().get("show") is True, 3.0)
        check("a connected tag makes the panel draw", disp.tick() is True)
        msgs = hub.panel
        check("BEGIN, 88 chunks of 128 B or less, END", len(msgs) == 90 and msgs[0] == b"\x01"
              and msgs[-1] == b"\x03", len(msgs))
        check("the panel lists tag 0100", "0100" in disp.info()["shown"], disp.info())
        check("no change, no redraw", disp.tick() is False)
        check("the hub was released afterwards", app.display_busy is False)
        before = len(hub.panel)
        for addr in list(app.tag_seen):                  # every tag silent for > 2.2 intervals
            app.tag_seen[addr] = time.time() - 4000      # 0100 polls every 1800 s by now
        time.sleep(1.1)
        # the display's own 2 s ticker may get to this redraw before the call below does
        disp.tick()
        check("a tag silent for 2.2 of its intervals leaves the panel",
              wait_for(lambda: disp.info()["shown"] == [] and not app.display_busy, 5.0)
              and len(hub.panel) == before + 90, disp.info())
        check("an empty, unchanged panel is left alone", disp.tick() is False)
        disp.last_drawn = time.time() - 4000             # the stats line is older than 30 min
        disp.last_push = 0.0
        before = len(hub.panel)
        check("stale statistics redraw an unchanged panel",
              (disp.tick() or wait_for(lambda: len(hub.panel) > before, 5.0))
              and wait_for(lambda: not app.display_busy, 5.0) and len(hub.panel) == before + 90)
        disp.configure(stats=False)
        disp.last_drawn = time.time() - 4000
        disp.last_push = 0.0
        check("without statistics an unchanged panel stays", disp.tick() is False)
        disp.configure(stats=True, rotate=270)
        from shelfkit import hub_display as hubdisp_mod
        check("the frame is landscape, turned onto the 152x296 panel",
              hubdisp_mod.render([0x100]).size == (296, 152)
              and hubdisp_mod.render([0x100], rotate=270).size == (152, 296))
        check("a bad rotation is refused", disp.configure(rotate=45)["rotate"] == 270)
        check("the display API answers", get("/api/hub-display")["timeout_s"] == 300)
        post("/api/hub-display", {"enabled": False})
        check("the display API configures", get("/api/hub-display")["enabled"] is False)
        app.tag_seen[0x100] = time.time()

        # page settings: validated, stored, and shared through /api/state
        check("prefs start at the defaults", get("/api/state")["prefs"]["late_after_s"] == 330)
        saved = post("/api/prefs", {"late_after_s": 400, "low_battery_v": 2.6, "fleet_view": "table"})
        check("prefs save", saved.get("ok") is True and saved["prefs"]["late_after_s"] == 400, saved)
        check("prefs reach the state", get("/api/state")["prefs"]["fleet_view"] == "table")
        try:
            post("/api/prefs", {"late_after_s": 9000, "silent_after_s": 700})
            refused = False
        except urllib.error.HTTPError as err:
            refused = err.code == 400 and not json.loads(err.read())["ok"]
        check("an impossible time is refused", refused)
        check("a refused change stores nothing", get("/api/state")["prefs"]["late_after_s"] == 400)
        try:
            post("/api/prefs", {"late_after_s": 700, "silent_after_s": 650})
            refused = False
        except urllib.error.HTTPError as err:
            refused = err.code == 400
        check("times out of order are refused", refused)

        # alias CSV: export, then import (including a tag that has not been heard)
        post("/api/tags/0100", {"alias": "A, \"quoted\"", "notes": "n1", "grid_row": 2, "grid_col": 5})
        exported = urllib.request.urlopen(base + "/api/aliases.csv", timeout=20).read().decode()
        check("the export has a header and the tag", exported.startswith("hex_id,alias,notes,shelf,slot")
              and "0100" in exported and '"A, ""quoted"""' in exported, exported)
        result = post("/api/aliases", {"csv": "hex_id,alias,notes,shelf,slot\n"
                                              "0100,Dairy,,1,2\n0abc,Bread,fresh,,\nzzzz,Bad,,,\n"})["result"]
        check("the import applies good rows and reports bad ones",
              result["imported"] == 2 and len(result["problems"]) == 1, result)
        meta = get("/api/state")["tag_info"]["256"]
        check("an import sets alias and clears blanks",
              meta["alias"] == "Dairy" and meta["notes"] is None and meta["row"] == 1, meta)
        check("an import keeps a tag that has not been heard", app.tag_meta[0x0ABC]["alias"] == "Bread")

        # the shelf wall's drag and drop, shelf names, sizes and the inspector's order
        moved = post("/api/tags/layout", {
            "tags": [{"hex": "0100", "grid_row": 3, "grid_col": 1},
                     {"hex": "0ABC", "grid_row": 3, "grid_col": 2}],
            "shelf_names": {"3": "Dairy aisle"}})
        meta = moved["state"]["tag_info"]["256"]
        check("a layout places several tags at once",
              moved.get("ok") is True and meta["row"] == 3 and meta["col"] == 1
              and app.tag_meta[0x0ABC]["row"] == 3, moved.get("error"))
        check("a layout names the shelf",
              moved["state"]["prefs"]["shelf_names"] == {"3": "Dairy aisle"})
        try:
            post("/api/tags/layout", {"tags": [{"hex": "0100", "grid_row": 4, "grid_col": 1},
                                               {"hex": "zz", "grid_row": 1, "grid_col": 1}]})
            refused = False
        except urllib.error.HTTPError as err:
            refused = err.code == 400
        check("a layout with a bad tag is refused", refused)
        check("a refused layout moves nothing", app.tag_meta[0x0100]["row"] == 3)
        post("/api/tags/layout", {"tags": [{"hex": "0ABC", "grid_row": None, "grid_col": None}]})
        check("a layout takes a tag off the shelves", app.tag_meta[0x0ABC]["row"] is None)
        saved = post("/api/prefs", {"wall_size": "small",
                                    "inspector_order": ["firmware", "battery", "nonsense"]})
        check("the new tag sizes and the section order save",
              saved["prefs"]["wall_size"] == "small"
              and saved["prefs"]["inspector_order"][:2] == ["firmware", "battery"], saved["prefs"])
        post("/api/prefs", {"wall_size": "full"})

        # ── flashing: the serial bootloader and the debugger ──
        flash0 = get("/api/state")["flash"]
        check("the flash starts idle with four steps",
              flash0["active"] is False and [x["key"] for x in flash0["steps"]]
              == ["connect", "erase", "program", "run"], flash0)

        def wait_flash(timeout: float = 30.0) -> dict:
            end = time.time() + timeout
            while time.time() < end:
                info = get("/api/state")["flash"]
                if not info["active"] and info["result"]:
                    return info
                time.sleep(0.1)
            return get("/api/state")["flash"]

        hex_lines = [":020000040000FA", ":10000000" + "00" * 16 + "F0", ":00000001FF"]
        app_hex = tmp / "tag-app.hex"
        app_hex.write_text("\n".join(hex_lines) + "\n")
        full_hex = tmp / "tag-full-test.hex"
        full_hex.write_text("\n".join(hex_lines) + "\n")
        tag_pane = app.keys[1]

        started = post("/api/flash", {"method": "serial", "path": str(app_hex), "pane": tag_pane})
        check("a serial flash starts", started.get("ok") is True, started)
        done = wait_flash()
        check("the serial flash finishes", done["result"] == "ok", done)
        check("every serial step is done", all(x["state"] == "done" for x in done["steps"]),
              done["steps"])
        check("the hex lines reached the bootloader", PORTS["SMOKE2"].hex_lines == hex_lines,
              PORTS["SMOKE2"].hex_lines)
        check("the bootloader was told to run", PORTS["SMOKE2"].booted)
        check("the pane is open again afterwards", app.panes[tag_pane].worker.is_open)
        check("the flash is in the event log",
              any(e[3] == "flash" for e in get("/api/poll?c=&e=0")["events"]))
        check("the flash output is served",
              any("Banner" in line for line in get("/api/flash")["flash"]["log"]))

        # a serial flash through any port: one no pane uses, and a pane's port by name
        started = post("/api/flash", {"method": "serial", "path": str(app_hex), "port": "SMOKE9"})
        check("a serial flash starts on a port no pane uses", started.get("ok") is True, started)
        done = wait_flash()
        check("the flash on a free port finishes", done["result"] == "ok", done)
        check("its hex lines reached that port", PORTS["SMOKE9"].hex_lines == hex_lines,
              PORTS["SMOKE9"].hex_lines)
        PORTS["SMOKE2"].hex_lines = []
        post("/api/flash", {"method": "serial", "path": str(app_hex), "port": "smoke2"})
        done = wait_flash()
        check("a flash on a pane's port goes through that pane",
              done["result"] == "ok" and PORTS["SMOKE2"].hex_lines == hex_lines
              and app.panes[tag_pane].worker.is_open, done)

        # moving a pane to another port; the hub's port is refused
        moved = post(f"/api/pane/{tag_pane}/port", {"port": "SMOKE3"})
        check("a pane moves to another port", moved.get("ok") is True
              and app.panes[tag_pane].spec.port == "SMOKE3"
              and app.panes[tag_pane].worker.is_open, moved)
        try:
            clash = post(f"/api/pane/{tag_pane}/port", {"port": app.panes["hub"].spec.port})
        except urllib.error.HTTPError as err:   # 409: refused
            clash = json.loads(err.read())
        check("moving onto the hub's port is refused", clash.get("ok") is False
              and app.panes[tag_pane].spec.port == "SMOKE3", clash)
        back = post(f"/api/pane/{tag_pane}/port", {"port": "SMOKE2"})
        check("and back again", back.get("ok") is True
              and app.panes[tag_pane].spec.port == "SMOKE2", back)

        # the debugger: a fake axsdb prints the real tool's lines
        from shelfkit import flasher as flasher_mod
        windows = sys.platform.startswith("win")
        ext = ".bat" if windows else ".sh"
        ok_tool, bad_tool = tmp / f"fake-axsdb{ext}", tmp / f"fail-axsdb{ext}"
        argv_file = tmp / "argv.txt"
        flasher_mod.AXSDB_NAMES = (*flasher_mod.AXSDB_NAMES, ok_tool.name, bad_tool.name)
        if windows:
            ok_tool.write_text("@echo off\r\necho %*>\"" + str(argv_file) + "\"\r\n"
                               "echo Programming Serial 39DC0854\r\necho Bulk erase...\r\n"
                               "echo Flash program...\r\necho Run program...\r\n")
            bad_tool.write_text("@echo off\r\necho Programming Serial 39DC0854\r\n"
                                "echo Bulk erase...\r\necho ERROR: debugger lost\r\nexit /b 3\r\n")
        else:
            ok_tool.write_text("#!/bin/sh\necho \"$@\" > '" + str(argv_file) + "'\n"
                               "echo Programming Serial 39DC0854\necho Bulk erase...\n"
                               "echo Flash program...\necho Run program...\n")
            bad_tool.write_text("#!/bin/sh\necho Programming Serial 39DC0854\necho Bulk erase...\n"
                                "echo ERROR: debugger lost\nexit 3\n")
            ok_tool.chmod(0o755)
            bad_tool.chmod(0o755)

        try:
            post("/api/prefs", {"axsdb_path": str(tmp / "nowhere" / "axsdb.exe")})
            refused = False
        except urllib.error.HTTPError as err:
            refused = err.code == 400
        check("a missing axsdb path is refused", refused)
        saved = post("/api/prefs", {"axsdb_path": str(ok_tool)})
        check("an axsdb path is stored", saved.get("ok") is True
              and saved["prefs"]["axsdb_path"] == str(ok_tool), saved)
        check("the page can see axsdb was found", get("/api/state")["flash"]["axsdb"]["found"])

        try:
            post("/api/flash", {"method": "debugger", "path": str(app_hex)})
            guarded = None
        except urllib.error.HTTPError as err:
            guarded = json.loads(err.read())
        check("an image without a bootloader needs confirming before --eraseall",
              guarded is not None and guarded.get("needs_confirm") is True, guarded)

        post("/api/flash", {"method": "debugger", "path": str(full_hex)})
        done = wait_flash()
        check("the debugger flash finishes", done["result"] == "ok", done)
        check("every debugger step is done", all(x["state"] == "done" for x in done["steps"]),
              done["steps"])
        check("the chip's serial number is read from the output", done["serial"] == "39DC0854", done)
        argv = argv_file.read_text() if argv_file.exists() else ""
        check("axsdb got the erase and program flags",
              "--eraseall" in argv and "--flashprog" in argv and full_hex.name in argv, argv)

        post("/api/prefs", {"axsdb_path": str(bad_tool)})
        post("/api/flash", {"method": "debugger", "path": str(full_hex)})
        done = wait_flash()
        steps = {x["key"]: x["state"] for x in done["steps"]}
        check("a failing debugger reports the step it failed on",
              done["result"] == "failed" and steps["erase"] == "failed"
              and steps["connect"] == "done" and steps["program"] == "waiting", done)
        check("the failure carries the tool's own words",
              "code 3" in (done["error"] or "") and "debugger lost" in (done["error"] or ""), done)

        # a page on another site must not be able to start any of this
        request = urllib.request.Request(
            base + "/api/prefs", data=b"{}", method="POST",
            headers={"Content-Type": "application/json", "Origin": "http://evil.example"})
        try:
            urllib.request.urlopen(request, timeout=20)
            blocked = False
        except urllib.error.HTTPError as err:
            blocked = err.code == 403
        check("a cross-site POST is refused", blocked)
        request = urllib.request.Request(
            base + "/api/prefs", data=b"{}", method="POST",
            headers={"Content-Type": "application/json", "Origin": base})
        check("a same-site POST is accepted", json.loads(urllib.request.urlopen(request, timeout=20).read())["ok"])
        post("/api/prefs", {"axsdb_path": ""})

        # the debugger runs beside a busy hub; a serial flash only waits on the hub's own port
        post("/api/prefs", {"axsdb_path": str(ok_tool)})
        hub_pane = get("/api/state")["hub"]
        app.sending = True                       # the hub is mid-transfer
        try:
            post("/api/flash", {"method": "debugger", "path": str(full_hex)})
            started = True
        except urllib.error.HTTPError as err:
            started = False
        check("the debugger flashes while the hub is busy", started)
        check("a debugger flash leaves the hub's queue running", not app.flash.blocks_hub)
        wait_flash()
        try:
            post("/api/flash", {"method": "serial", "path": str(app_hex), "pane": hub_pane})
            refused = False
        except urllib.error.HTTPError as err:
            refused = err.code == 409
        check("a serial flash on the busy hub's own port is refused", refused)
        post("/api/flash", {"method": "serial", "path": str(app_hex), "pane": tag_pane})
        check("a serial flash on the other port runs beside a busy hub",
              wait_flash()["result"] == "ok")
        app.sending = False

        # serial ports are settings too
        shown = get("/api/state")["prefs"]
        check("the ports are in the settings", shown["hub_port"] == "SMOKE1"
              and shown["tag_port"] == "SMOKE2", shown)
        try:
            post("/api/prefs", {"tag_port": "smoke1"})
            refused = False
        except urllib.error.HTTPError as err:
            refused = err.code == 400
        check("the tag can't take the hub's port", refused)
        check("a refused port changes nothing", get("/api/state")["prefs"]["tag_port"] == "SMOKE2")
        saved = post("/api/prefs", {"tag_port": "SMOKE3"})
        check("a new tag port is stored", saved["prefs"]["tag_port"] == "SMOKE3", saved)
        check("the pane follows the setting",
              [x["port"] for x in get("/api/state")["panes"] if x["key"] == tag_pane] == ["SMOKE3"])
        post("/api/prefs", {"tag_port": "SMOKE2"})
        hidden = post("/api/prefs", {"show_tag_port": False})
        check("the tag port can be hidden", hidden["prefs"]["show_tag_port"] is False)
        check("hiding it closes it", not [x for x in get("/api/state")["panes"]
                                          if x["key"] == tag_pane][0]["open"])
        post("/api/prefs", {"show_tag_port": True})

        # filtered /api/log, /api/admin/status, /api/admin/restart and MCP bridge
        import os
        from shelfkit import mcp_server, supervisor
        log_json = get("/api/log?format=json&tail=5")
        check("filtered /api/log returns json lines",
              isinstance(log_json.get("lines"), list) and len(log_json["lines"]) <= 5
              and log_json["total"] >= log_json["returned"]
              and isinstance(log_json.get("last_arrival"), int), log_json)
        log_after = get(f"/api/log?format=json&after={log_json['last_arrival']}")
        check("/api/log after= returns empty when nothing newer",
              log_after["lines"] == [], log_after)
        log_grep = get("/api/log?format=json&grep=PONG")
        check("/api/log grep filters lines",
              all("pong" in line.lower() for line in log_grep["lines"]), log_grep)
        log_badre = get("/api/log?format=json&re=1&grep=[unclosed")
        check("/api/log invalid regex falls back cleanly",
              isinstance(log_badre.get("lines"), list), log_badre)
        try:
            get("/api/log?format=json&grep=" + "a" * 205)
            too_long = False
        except urllib.error.HTTPError as err:
            too_long = err.code == 400
        check("/api/log rejects grep over 200 chars", too_long)

        adm = get("/api/admin/status")
        check("/api/admin/status reports pid and unsupervised in test",
              adm["ok"] and adm["pid"] == os.getpid() and adm["supervised"] is False, adm)
        try:
            req = urllib.request.Request(
                base + "/api/admin/status",
                headers={"X-Forwarded-For": "10.0.0.5"},
            )
            urllib.request.urlopen(req, timeout=20)
            proxied_blocked = False
        except urllib.error.HTTPError as err:
            proxied_blocked = err.code == 403
        check("/api/admin/status refuses proxied X-Forwarded-For", proxied_blocked)
        try:
            post("/api/admin/restart", {})
            refused = False
        except urllib.error.HTTPError as err:
            refused = err.code == 409
        check("/api/admin/restart refuses when unsupervised", refused)

        restarted = []
        app.supervised = True
        app._restart_cb = lambda: restarted.append(True)
        app.sending = True
        try:
            post("/api/admin/restart", {})
            busy_refused = False
        except urllib.error.HTTPError as err:
            busy_refused = err.code == 409
        app.sending = False
        check("/api/admin/restart refuses while sending", busy_refused and not restarted)
        res = post("/api/admin/restart", {})
        check("/api/admin/restart accepts when supervised and idle",
              res["ok"] and res["restarting"] and len(restarted) == 1, res)
        app.supervised = False
        app._restart_cb = None

        check("supervisor.check_syntax finds no errors",
              supervisor.check_syntax(Path(__file__).resolve().parent.parent) == [])
        check("supervisor adds --no-browser on restart",
              "--no-browser" in supervisor._child_args(["hub=COM4"], restarted=True)
              and "--no-browser" not in supervisor._child_args(["hub=COM4"], restarted=False))

        old_url = os.environ.get("SHELFKIT_URL")
        os.environ["SHELFKIT_URL"] = base
        try:
            init_r = mcp_server.handle_message({
                "jsonrpc": "2.0", "id": 1, "method": "initialize",
                "params": {"protocolVersion": "2025-06-18"},
            })
            check("MCP initialize replies with tools capability",
                  init_r["result"]["protocolVersion"] == "2025-06-18"
                  and "tools" in init_r["result"]["capabilities"], init_r)
            check("MCP initialize tells the agent what ShelfKit is and where to read on",
                  all(w in init_r["result"].get("instructions", "")
                      for w in ("shelfkit_status", "Ganymede", "AGENTS.md")), init_r)
            list_r = mcp_server.handle_message({"jsonrpc": "2.0", "id": 2, "method": "tools/list"})
            tool_names = {t["name"] for t in list_r["result"]["tools"]}
            check("MCP tools/list exposes status, log and restart",
                  {"shelfkit_status", "shelfkit_hub_log", "shelfkit_restart_server",
                   "shelfkit_tag_detail", "shelfkit_tag_action"} <= tool_names, tool_names)
            st_r = mcp_server.handle_message({
                "jsonrpc": "2.0", "id": 3, "method": "tools/call",
                "params": {"name": "shelfkit_status", "arguments": {"active_within_hours": 0}},
            })
            st_body = json.loads(st_r["result"]["content"][0]["text"])
            check("MCP shelfkit_status returns live server state",
                  not st_r["result"]["isError"] and st_body["admin"]["pid"] == os.getpid()
                  and isinstance(st_body["tags"], list), st_body)
            for bad_path in (
                "Release/shelfkit-europa-full-latest.hex",
                "Release/shelfkit-ax8052-bootloader-latest.hex",
                "Release/shelfkit-io-probe-latest.hex",
            ):
                blk = mcp_server.handle_message({
                    "jsonrpc": "2.0", "id": 4, "method": "tools/call",
                    "params": {"name": "shelfkit_flash_serial", "arguments": {"path": bad_path}},
                })
                check(f"MCP serial flash refuses {Path(bad_path).name}", blk["result"]["isError"], blk)
            ota_hub = mcp_server.handle_message({
                "jsonrpc": "2.0", "id": 5, "method": "tools/call",
                "params": {"name": "shelfkit_tag_action",
                           "arguments": {"action": "ota", "tag": "0100",
                                         "path": "Release/shelfkit-galileo-latest.hex"}},
            })
            check("MCP OTA refuses hub image", ota_hub["result"]["isError"], ota_hub)
            cancel_noarg = mcp_server.handle_message({
                "jsonrpc": "2.0", "id": 6, "method": "tools/call",
                "params": {"name": "shelfkit_tag_action", "arguments": {"action": "cancel_queue"}},
            })
            check("MCP cancel_queue requires job_id or all=true",
                  cancel_noarg["result"]["isError"], cancel_noarg)
            unsup_r = mcp_server.handle_message({
                "jsonrpc": "2.0", "id": 7, "method": "tools/call",
                "params": {"name": "shelfkit_restart_server", "arguments": {}},
            })
            check("MCP shelfkit_restart_server refuses unsupervised server cleanly",
                  unsup_r["result"]["isError"]
                  and "unsupervised" in unsup_r["result"]["content"][0]["text"], unsup_r)
            # Subprocess stdio UTF-8 test (including 0xC3 0x81 'Á' which breaks cp1252) + batch
            import subprocess as _sp
            mcp_py = Path(__file__).resolve().parent.parent / "shelfkit" / "mcp_server.py"
            mcp_proc = _sp.run(
                [sys.executable, str(mcp_py)],
                input=(
                    json.dumps([
                        {"jsonrpc": "2.0", "id": 10, "method": "ping"},
                        {"jsonrpc": "2.0", "id": 11, "method": "tools/call",
                         "params": {"name": "shelfkit_hub_log", "arguments": {"grep": "Áéü"}}},
                    ], ensure_ascii=False) + "\n"
                ).encode("utf-8"),
                stdout=_sp.PIPE, stderr=_sp.PIPE,
                env={**os.environ, "SHELFKIT_URL": base},
                timeout=15,
            )
            batch_out = json.loads(mcp_proc.stdout.decode("utf-8").strip())
            check("MCP stdio handles UTF-8 (0x81) and batch with LF only",
                  mcp_proc.returncode == 0 and b"\r\n" not in mcp_proc.stdout
                  and len(batch_out) == 2 and not batch_out[1]["result"]["isError"],
                  (mcp_proc.returncode, mcp_proc.stderr))
        finally:
            if old_url is None:
                os.environ.pop("SHELFKIT_URL", None)
            else:
                os.environ["SHELFKIT_URL"] = old_url

        # a restart brings the settings back
        for pane in app.panes.values():
            pane.worker.close()
        server.shutdown()
        store.close()

        app2, store2, server2, base2 = boot(db, auto_open=False)
        time.sleep(0.8)
        state = json.loads(urllib.request.urlopen(base2 + "/api/state", timeout=20).read())
        check("prefs come back after a restart",
              state["prefs"]["late_after_s"] == 400 and state["prefs"]["fleet_view"] == "table",
              state["prefs"])
        for pane in app2.panes.values():
            pane.worker.close()
        server2.shutdown()
        store2.close()
    finally:
        import shutil
        shutil.rmtree(tmp, ignore_errors=True)

    print("\nRESULT:", "PASS" if not FAILED else f"FAIL {FAILED}")
    return 0 if not FAILED else 1


if __name__ == "__main__":
    sys.exit(main())
