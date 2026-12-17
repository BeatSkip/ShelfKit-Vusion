#!/usr/bin/env python3
"""Tests for the app tools: typed settings, bundled fonts, installing apps from git.

    python ShelfKit-Server/tests/apptools_test.py

No pytest, no hardware, no internet (git clones a local repository). Exit code 0 = all passed.
"""

from __future__ import annotations

import importlib.util
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

SERVER = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SERVER))

from shelfkit import store as store_mod  # noqa: E402
from shelfkit.inkservices import InkApp, develop, install, scaffold  # noqa: E402
from shelfkit.inkservices.host import AppHost  # noqa: E402

FAILED: list[str] = []


def check(name: str, ok: bool, detail=None) -> None:
    if ok:
        print(f"  PASS {name}")
        return
    FAILED.append(name)
    print(f"  FAIL {name}" + (f"  <<< {detail}" if detail is not None else ""))


def refused(fn, *args, **kw) -> str:
    """The message of the ValueError fn raises, or "" when it raises none."""
    try:
        fn(*args, **kw)
    except ValueError as exc:
        return str(exc)
    return ""


def make_host(tmp: Path, name: str, root: Path):
    s = store_mod.Store(tmp / f"{name}.db")
    sent = []

    def enqueue(kind, addr, label, **params):
        sent.append((kind, addr, params))
        return {"ok": True}
    return AppHost(s, enqueue, lambda h: {}, root=root, image_dir=tmp / name / "apps"), s, sent


TYPED = '''from shelfkit.inkservices import InkApp
app = InkApp("typed", title="Typed")
app.config_field("at", label="Remind at", default="20:00", type="time")
app.config_field("days", label="Days", default="7", type="number", min=0, max=7, step=1)
app.config_field("loud", label="Loud", default=False, type="toggle")
app.config_field("unit", label="Unit", default="c", type="choice", options=[("c", "Celsius"), ("f", "Fahrenheit")])

@app.render
def draw(tag, canvas):
    canvas.text((4, 4), f"{tag.config['at']} {tag.config['loud']}", size=14)
'''


def test_fields(tmp: Path) -> None:
    print("typed settings")
    a = InkApp("x")
    a.config_field("name")
    a.config_field("at", label="At", default="20:00", type="time")
    a.config_field("day", type="date")
    a.config_field("lat", label="Latitude", type="number", min=-90, max=90, help="52.09 for Utrecht")
    a.config_field("n", type="number", min=0, step=1)
    a.config_field("on", type="toggle")
    a.config_field("unit", type="choice", options=["C", ("F", "Fahrenheit")], default="C")
    d = {f.key: f.as_dict() for f in a.config_fields}
    check("a field without a type is text", d["name"]["type"] == "text", d["name"])
    check("a number carries its limits and help", (d["lat"]["min"], d["lat"]["max"], d["lat"]["help"])
          == (-90, 90, "52.09 for Utrecht"), d["lat"])
    check("a choice lists value and label",
          d["unit"]["options"] == [["C", "C"], ["F", "Fahrenheit"]], d["unit"])
    check("a toggle defaults to off", a.config_defaults()["on"] is False)

    ok = a.check_config({"name": " Oz ", "at": "7:05", "day": "2026-12-17", "lat": "52,09",
                         "on": "true", "unit": "F"})
    check("good values are made uniform", ok == {"name": " Oz ", "at": "07:05", "day": "2026-12-17",
                                                 "lat": "52.09", "on": True, "unit": "F"}, ok)
    check("an empty value falls back to the default", a.check_config({"at": "", "name": ""}) == {})
    check("a switched-off toggle is kept", a.check_config({"on": False}) == {"on": False})
    check("undeclared keys pass through", a.check_config({"old": "1"}) == {"old": "1"})
    for key, value in (("at", "25:99"), ("day", "2026-02-30"), ("lat", "north"), ("lat", "91"),
                       ("lat", "nan"), ("n", "1.5"), ("unit", "K"), ("on", "maybe")):
        msg = refused(a.check_config, {key: value})
        check(f"{key}={value} is refused by name", msg.startswith((d[key]["label"])), msg)

    check("an unknown type is refused", "type" in refused(a.config_field, "z", type="colour"))
    check("a choice needs options", "options" in refused(a.config_field, "z", type="choice"))
    check("a default must fit its type", bool(refused(a.config_field, "z", type="time", default="late")))

    root = tmp / "typed-apps"
    (root / "typed").mkdir(parents=True)
    (root / "typed" / "app.py").write_text(TYPED, encoding="utf-8")
    h, s, sent = make_host(tmp, "typed", root)
    r = h.bind("0101", "typed", {"at": "99:00"})
    check("starting with a bad setting is refused", not r["ok"] and "Remind at" in r["error"], r)
    check("and the tag is left alone", s.app_binding("0101") is None and not sent)
    check("bind with good settings", h.bind("0101", "typed", {"at": "8:30", "loud": True})["ok"])
    r = h.set_config("0101", {"days": "9"})
    check("a bad setting is refused", not r["ok"] and "Days" in r["error"], r)
    check("and the old ones stay", h.store_of("typed").config("0101") == {"at": "08:30", "loud": True},
          h.store_of("typed").config("0101"))
    h.close()
    s.close()


def test_scaffold() -> None:
    print("typed settings in the New app wizard")
    spec = {"id": "n", "title": "N", "fields": ["Place", {"label": "Wake at", "type": "time"},
                                                {"label": "Loud", "type": "toggle"}]}
    src = scaffold.files(spec)["app.py"]
    check("a plain label is still a text field",
          'app.config_field("place", label="Place", default="")' in src, src)
    check("a typed field is written with its type",
          'app.config_field("wake_at", label="Wake at", default="", type="time")' in src, src)
    check("a toggle starts off",
          'app.config_field("loud", label="Loud", default=False, type="toggle")' in src, src)
    check("an unknown type is refused",
          "type" in refused(scaffold.files, {"id": "n", "title": "N", "fields": [{"label": "A", "type": "x"}]}))


def test_fonts() -> None:
    print("bundled fonts")
    from shelfkit import service_image
    from shelfkit.service_image import font
    text = "The quick brown fox 0123456789"
    made = {(m, b): font(16, mono=m, bold=b) for m in (False, True) for b in (False, True)}
    here = SERVER / "shelfkit" / "fonts"
    check("every font comes from the server's own folder",
          all(Path(f.path).parent == here for f in made.values()), [f.path for f in made.values()])
    check("regular and bold differ, also in mono", len({f.path for f in made.values()}) == 4)
    check("mono is mono", made[True, False].getlength("iiii") == made[True, False].getlength("MMMM"))
    check("the licence is there", (here / "LICENSE").is_file())
    # the characters a home in Europe needs, and the same widths on every machine
    missing = [c for c in "\u00e9\u00e8\u00eb\u00ef\u00fc\u00f1\u00df\u20ac\u00b0\u2013\u2026"
               if made[False, False].getmask(c).getbbox() == made[False, False].getmask("\uffff").getbbox()]
    check("accents and signs are in the font", not missing, missing)
    # setup.cmd looks at the fonts too; it broke once when they moved into the server
    path = SERVER.parent / "ShelfKit-Firmware" / "tooling" / "check-setup.py"
    spec = importlib.util.spec_from_file_location("check_setup", path)
    setup = importlib.util.module_from_spec(spec)
    sys.modules["check_setup"] = setup
    spec.loader.exec_module(setup)
    report = setup.Report()
    setup.check_fonts(report)
    check("the setup script finds them", report.failed == 0 and report.absent == 0)
    widths = [round(font(s, bold=b).getlength(text)) for s in (10, 12, 16, 24) for b in (False, True)]
    check("text takes the same room everywhere", widths == WIDTHS, widths)


WIDTHS = [157, 162, 183, 208, 243, 269, 369, 405]


# ── installing apps ──────────────────────────────────────────────────────────
def app_source(app_id: str, title: str, extra: str = "") -> str:
    # proof.txt would show that the code ran
    return (f'''from pathlib import Path
from shelfkit.inkservices import InkApp
(Path(__file__).parent / "proof.txt").write_text("ran")
app = InkApp("{app_id}", title="{title}", description="About {title}", icon="cloud")
{extra}

@app.render
def draw(tag, canvas):
    canvas.text((4, 4), "{title}", size=14)
''')


def git(folder: Path, *args: str) -> str:
    return subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.com",
                           "-c", "commit.gpgsign=false", *args],
                          cwd=folder, check=True, capture_output=True, text=True).stdout.strip()


def publish(repo: Path, files: dict[str, str | None]) -> str:
    """Commit these files to the repository (None deletes one); returns the commit."""
    if not (repo / ".git").exists():
        repo.mkdir(parents=True)
        git(repo, "init", "-q", "-b", "main")
    for name, text in files.items():
        path = repo / name
        if text is None:
            path.unlink()
            continue
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
    git(repo, "add", "-A")
    git(repo, "commit", "-q", "-m", "x")
    return git(repo, "rev-parse", "HEAD")


def test_links(tmp: Path) -> None:
    print("app links")
    p = install.parse_link
    check("a repository", p("https://github.com/o/r") == ("https://github.com/o/r", "", ""), p("https://github.com/o/r"))
    check("a folder in a branch", p("https://github.com/o/r/tree/main/apps/bus/")
          == ("https://github.com/o/r", "main", "apps/bus"))
    check("a file of the app", p("https://github.com/o/r/blob/dev/apps/bus/app.py")
          == ("https://github.com/o/r", "dev", "apps/bus"))
    check("another git host", p("https://codeberg.org/o/r.git") == ("https://codeberg.org/o/r.git", "", ""))
    for bad in ("http://github.com/o/r", "file:///c:/x", "ext::sh -c x", "git@github.com:o/r.git", "--upload-pack=x",
                "https://user:pw@github.com/o/r", "https://github.com/o/r/tree/main/../../x", "https://github.com/o/r/tree/--x/a", ""):
        try:
            p(bad)
            check(f"{bad or 'nothing'} is refused", False)
        except install.InstallError:
            check(f"{bad or 'nothing'} is refused", True)


def test_install(tmp: Path) -> None:
    print("install and update from git")
    repo = tmp / "repo"
    first = publish(repo, {"README.md": "x", "bus/app.py": app_source("bus", "Bus times"),
                           "bus/notes.txt": "one", "bus/img/a.png": "not really", "bus/data/app.db": "theirs",
                           "bus/.hidden": "x", "other/app.py": app_source("other", "Other"),
                           "broken/app.py": "app = 1\n"})
    root = tmp / "inst-apps"
    root.mkdir()
    h, s, sent = make_host(tmp, "inst", root)
    link = {"url": str(repo), "ref": "", "path": ""}          # parse_link only lets https through
    found = install.look(h, **link)
    ids = {a["id"]: a for a in found["apps"]}
    check("every app in the repository is offered", set(ids) == {"bus", "other"}, found)
    check("with its name and description, read without running it",
          (ids["bus"]["title"], ids["bus"]["description"]) == ("Bus times", "About Bus times"), ids)
    check("with its code, to read first", "InkApp" in {f["name"]: f["text"] for f in ids["bus"]["files"]}["app.py"])
    check("and the folder that is no app is named", any("broken" in n for n in found["notes"]), found["notes"])
    check("looking installs nothing", not list(root.iterdir()))

    r = install.install(h, found["job"], "bus")
    folder = root / "bus"
    check("installed", r["ok"] and (folder / "app.py").is_file() and (folder / "img" / "a.png").is_file(), r)
    check("without its data, hidden files or git", not (folder / "data").exists()
          and not (folder / ".hidden").exists() and not (folder / ".git").exists())
    entry = next(a for a in h.apps() if a["id"] == "bus")
    check("it is disabled, with its name", entry["disabled"] and entry["title"] == "Bus times", entry)
    check("none of its code has run", not (folder / "proof.txt").exists())
    h.reload()
    check("also not after a reload", not (folder / "proof.txt").exists() and h.loaded["bus"].disabled)
    check("where it came from is kept", entry["source"]["url"] == str(repo) and entry["source"]["commit"] == first
          and entry["source"]["path"] == "bus", entry["source"])
    try:
        install.install(h, install.look(h, **link)["job"], "bus")
        check("a second install is refused", False)
    except install.InstallError as exc:
        check("a second install is refused", "already" in str(exc), exc)

    check("enabling it runs it", h.enable("bus")["ok"] and h.loaded["bus"].app is not None)
    h.bind("0101", "bus")
    h.store_of("bus").set_state("0101", {"n": 3})

    u = install.check_update(h, "bus")
    check("nothing newer", u["current"] and not u["changes"], u)
    (folder / "notes.txt").write_text("mine", encoding="utf-8")
    second = publish(repo, {"bus/app.py": app_source("bus", "Bus times 2"), "bus/new.xml": "<x/>",
                            "bus/img/a.png": None})
    u = install.check_update(h, "bus")
    kinds = {c["name"]: c["kind"] for c in u["changes"]}
    check("the update lists what changes", not u["current"] and kinds.get("app.py") == "changed"
          and kinds.get("new.xml") == "added" and kinds.get("img/a.png") == "removed", u)
    check("with the difference to read", "+app = InkApp(\"bus\", title=\"Bus times 2\"" in
          next(c["diff"] for c in u["changes"] if c["name"] == "app.py"), u)
    check("and warns about files changed here", u["edited"] == ["notes.txt"], u)
    check("checking changes nothing", h.loaded["bus"].app.title == "Bus times")
    r = install.update(h, u["job"])
    check("updated and loaded", r["ok"] and not r["error"] and h.loaded["bus"].app.title == "Bus times 2", r)
    check("a removed file is gone, a new one is there", not (folder / "img" / "a.png").exists()
          and (folder / "new.xml").is_file())
    check("what the app stored is kept", h.store_of("bus").state("0101") == {"n": 3})
    check("the tag keeps running it", (s.app_binding("0101") or {}).get("app_id") == "bus")
    check("the new version is noted", h.apps()[0]["source"]["commit"] == second, h.apps())
    kept = develop.checkpoints(h, "bus")
    check("the old version is a checkpoint, with the owner's own edit", kept and
          (folder / "data" / "checkpoints" / kept[0]["id"] / "notes.txt").read_text() == "mine", kept)
    check("a used job is gone", "again" in str(_raises(install.update, h, u["job"])))

    publish(repo, {"bus/app.py": "app = 1\n"})
    check("an update that is no app any more is refused",
          "InkApp" in str(_raises(install.check_update, h, "bus")))
    check("a wizard app has nothing to update from",
          "not installed from" in str(_raises(install.check_update, h, _made(h))))
    link_dir = tmp / "evil"
    publish(link_dir, {"app.py": app_source("evil", "E")})
    blob = subprocess.run(["git", "hash-object", "-w", "--stdin"], cwd=link_dir, input="/etc/passwd",
                          capture_output=True, text=True, check=True).stdout.strip()
    git(link_dir, "update-index", "--add", "--cacheinfo", f"120000,{blob},link.txt")
    git(link_dir, "commit", "-q", "-m", "symlink")
    found = install.look(h, str(link_dir), "", "")
    check("a symbolic link is left out", "link.txt" not in found["apps"][0]["names"], found["apps"][0]["names"])
    check("an app at the top of a repository", found["apps"][0]["id"] == "evil")
    big = tmp / "big"
    publish(big, {"app.py": app_source("big", "B"), "blob.bin": "x" * (install.MAX_TOTAL + 1)})
    check("a huge app is refused", "MB" in " ".join(install.look(h, str(big), "", "")["notes"]))
    h.close()
    s.close()


def _raises(fn, *args):
    try:
        fn(*args)
    except install.InstallError as exc:
        return exc
    return None


def _made(h) -> str:
    h.create({"id": "mine", "title": "Mine"})
    return "mine"


def test_remove(tmp: Path) -> None:
    print("remove an app")
    root = tmp / "rm-apps"
    root.mkdir()
    h, s, sent = make_host(tmp, "rm", root)
    h.create({"id": "gone", "title": "Gone"})
    h.bind("0101", "gone")
    h.store_of("gone").set_state("0101", {"n": 1})
    from shelfkit.inkservices import appsettings
    appsettings.save(s, "gone", "secret", "key", "abc12345")
    r = install.remove(h, "gone")
    check("removed", r["ok"] and r["stopped"] == ["0101"] and "gone" not in h.loaded and not (root / "gone").exists(), r)
    check("the tag is free", s.app_binding("0101") is None)
    kept = Path(r["kept"])
    check("its files and data are kept aside", (kept / "app.py").is_file() and (kept / "data" / "app.db").is_file(), kept)
    check("its secrets are forgotten", appsettings.secret(s, "gone", "key") is None)
    check("the name is free again", h.create({"id": "gone", "title": "Gone"})["ok"])
    check("no such app", "no app" in str(_raises(install.remove, h, "../x")))
    h.close()
    s.close()


def main() -> int:
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
        tmp = Path(d)
        for test in TESTS:
            try:
                test(tmp) if test.__code__.co_argcount else test()
            except Exception as exc:  # noqa: BLE001 - report and keep going
                check(f"{test.__name__} ran", False, f"{type(exc).__name__}: {exc}")
    print("FAILED: " + ", ".join(FAILED) if FAILED else "ALL PASS")
    return 1 if FAILED else 0


TESTS = [test_fields, test_scaffold, test_fonts, test_links, test_install, test_remove]

if __name__ == "__main__":
    sys.exit(main())
