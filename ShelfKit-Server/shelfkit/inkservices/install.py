"""Install, update and remove apps from the Apps tab.

    look(host, url, ref, path)   fetch a git repository and list the apps in it
    install(host, job, app_id)   put one of them in inkapps/<id>/, DISABLED
    check_update(host, app_id)   fetch its repository again: what would change
    update(host, job)            checkpoint, then write those changes and load the app
    remove(host, app_id)         take the app out; its folder is moved aside, not deleted

An app is Python that runs inside the server, with everything the server may do. So
nothing here runs any of it: an app's name is read from its syntax tree, an installed
app starts disabled (a disabled app is not even imported), and an update is shown as a
list of differences before it is written. Enabling or updating is the owner's decision.

The repository is fetched with `git clone --depth 1 --no-checkout` and its files are
read straight out of git, so no hook, filter, submodule or symbolic link of it ever
does anything on this machine. Where an app came from is kept in the server's database
(settings key "inkapps.sources"), with a hash per file to tell the owner's edits from
the author's changes.
"""

from __future__ import annotations

import ast
import difflib
import hashlib
import importlib.util
import os
import re
import shutil
import subprocess
import tempfile
import threading
import time
import uuid
from pathlib import Path
from urllib.parse import unquote, urlsplit

from . import appsettings, develop
from .host import DISABLED_KEY, INSTALLED_KEY, ORIENT_KEY, SOURCES_KEY
from .loader import LoadedApp, load_app

MAX_FILES = 200
MAX_TOTAL = 5_000_000        # bytes of one app
MAX_TEXT = 256_000           # a file larger than this is not shown
MAX_APPS = 30                # offered from one repository
GIT_TIMEOUT = 120
JOBS_KEEP = 4
DIFF_LINES = 400

_ID = re.compile(r"[a-z0-9][a-z0-9_-]{0,63}")
_PART = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_. ()+-]*(?<![. ])")     # one folder or file name
_DEVICES = re.compile(r"(con|prn|aux|nul|com\d|lpt\d)(\..*)?", re.I)  # not file names on Windows
_REF = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_./-]*")

_jobs: dict[str, dict] = {}
_lock = threading.RLock()


class InstallError(Exception):
    """Something the owner can read and act on."""


# ── the link ─────────────────────────────────────────────────────────────────
def parse_link(link: str) -> tuple[str, str, str]:
    """(repository url, branch or tag or "", folder or "") of a link as copied from the
    browser: a repository, or a folder or file in it on GitHub (/tree/ and /blob/)."""
    link = str(link or "").strip()
    parts = urlsplit(link)
    if parts.scheme != "https" or not parts.hostname:
        raise InstallError("Paste a link that starts with https://, such as https://github.com/name/repository")
    if parts.username or parts.password:
        raise InstallError("Leave the user name and password out of the link: it is stored with the app.")
    steps = [unquote(x) for x in parts.path.split("/") if x]
    ref = path = ""
    if len(steps) > 3 and steps[2] in ("tree", "blob"):
        ref, inside = steps[3], steps[4:]
        if steps[2] == "blob":
            inside = inside[:-1]
        if not _REF.fullmatch(ref) or not all(_PART.fullmatch(x) for x in inside):
            raise InstallError("That link names a branch or folder this server cannot use.")
        path, steps = "/".join(inside), steps[:2]
    if len(steps) < 2 or not all(_PART.fullmatch(x) for x in steps):
        raise InstallError("That is not a link to a repository, such as https://github.com/name/repository")
    return f"https://{parts.netloc}/{'/'.join(steps)}", ref, path


# ── reading a repository ─────────────────────────────────────────────────────
def _git(args: list[str], cwd: str | None = None, data: bytes | None = None, scheme: str = "https") -> bytes:
    exe = shutil.which("git")
    if exe is None:
        raise InstallError("Installing apps needs git on the computer the server runs on (git-scm.com).")
    env = {**os.environ, "GIT_TERMINAL_PROMPT": "0", "GCM_INTERACTIVE": "never", "LC_ALL": "C"}
    cmd = [exe, "-c", "protocol.allow=never", "-c", f"protocol.{scheme}.allow=always", *args]
    try:
        run = subprocess.run(cmd, cwd=cwd, input=data, capture_output=True, env=env, timeout=GIT_TIMEOUT,
                             creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    except subprocess.TimeoutExpired:
        raise InstallError(f"The repository did not arrive within {GIT_TIMEOUT} seconds.") from None
    if run.returncode:
        lines = [x for x in run.stderr.decode("utf-8", "replace").splitlines() if x.startswith(("fatal:", "error:"))]
        raise InstallError("git could not read that repository: "
                           + (lines[0].split(":", 1)[1].strip() if lines else "no reason given"))
    return run.stdout


def _fetch(url: str, ref: str) -> tuple[str, dict]:
    """(commit, {path: (blob id, size)}, reader) of the newest version."""
    with tempfile.TemporaryDirectory(prefix="shelfkit-app-", ignore_cleanup_errors=True) as tmp:
        repo = str(Path(tmp) / "repo")
        _git(["clone", "--quiet", "--depth", "1", "--no-checkout", "--no-tags", "--template=",
              *(["--branch", ref] if ref else []), "--", url, repo],
             scheme="https" if url.startswith("https://") else "file")
        commit = _git(["rev-parse", "HEAD"], repo).decode().strip()
        tree = {}
        for line in _git(["ls-tree", "-r", "-l", "-z", "HEAD"], repo).split(b"\0"):
            if not line:
                continue
            head, _, name = line.partition(b"\t")
            mode, kind, blob, size = head.split()
            if kind == b"blob" and mode in (b"100644", b"100755"):      # no links, no submodules
                tree[name.decode("utf-8", "replace")] = (blob.decode(), int(size))
        return commit, _Tree(repo, tree).apps()


def _usable(name: str) -> bool:
    """A file an app may bring: no hidden files, nothing in data/, no caches."""
    parts = name.split("/")
    return (all(_PART.fullmatch(p) and not _DEVICES.fullmatch(p) for p in parts)
            and parts[0].lower() != "data" and "__pycache__" not in parts and not name.endswith(".pyc"))


class _Tree:
    def __init__(self, repo: str, files: dict) -> None:
        self.repo, self.files = repo, files

    def read(self, names: list[str]) -> dict[str, bytes]:
        asked = "".join(self.files[n][0] + "\n" for n in names).encode()
        out, data, at = {}, _git(["cat-file", "--batch"], self.repo, asked), 0
        for name in names:
            end = data.index(b"\n", at)
            size = int(data[at:end].split()[2])
            out[name] = data[end + 1:end + 1 + size]
            at = end + 1 + size + 1
        return out

    def apps(self) -> dict:
        """{folder: {"manifest", "files": {name: bytes}} or {"problem": text}}"""
        out = {}
        sources = [n for n in self.files if n == "app.py" or n.endswith("/app.py")]
        for source in sorted(sources, key=lambda n: (n.count("/"), n)):
            folder = source[:-len("app.py")]
            where = folder.rstrip("/")
            if self.files[source][1] > MAX_TEXT:
                out[where] = {"problem": "app.py is too large"}
                continue
            try:
                manifest = read_manifest(self.read([source])[source])
            except InstallError as exc:
                out[where] = {"problem": str(exc)}
                continue
            names = [n for n in self.files if n.startswith(folder) and _usable(n[len(folder):])]
            total = sum(self.files[n][1] for n in names)
            if len(names) > MAX_FILES or total > MAX_TOTAL:
                out[where] = {"problem": f"too large for an app: {len(names)} files, {total / 1e6:.1f} MB "
                                         f"(at most {MAX_FILES} files, {MAX_TOTAL / 1e6:.0f} MB)"}
                continue
            out[where] = {"manifest": manifest, "files": {n[len(folder):]: b for n, b in self.read(names).items()}}
        return out


def read_manifest(source: bytes) -> dict:
    """id, title, description and icon from  app = InkApp("id", ...)  in app.py, without running it."""
    try:
        tree = ast.parse(source, "app.py")
    except (SyntaxError, ValueError) as exc:
        raise InstallError(f"app.py has a mistake: {exc}") from None
    made = next((n.value for n in tree.body if isinstance(n, ast.Assign) and isinstance(n.value, ast.Call)
                 and any(isinstance(t, ast.Name) and t.id == "app" for t in n.targets)
                 and (getattr(n.value.func, "id", None) or getattr(n.value.func, "attr", None)) == "InkApp"), None)
    if made is None:
        raise InstallError('app.py does not make an app with  app = InkApp("name", ...)')
    given = {k.arg: k.value.value for k in made.keywords
             if isinstance(k.value, ast.Constant) and isinstance(k.value.value, str)}
    if made.args and isinstance(made.args[0], ast.Constant):
        given["app_id"] = made.args[0].value
    app_id = given.get("app_id")
    if not isinstance(app_id, str) or not _ID.fullmatch(app_id):
        raise InstallError("InkApp's first argument is not a plain app id (lower-case letters, digits, - and _)")
    needs = sorted({name.split(".")[0] for n in ast.walk(tree) if isinstance(n, (ast.Import, ast.ImportFrom))
                    for name in ([a.name for a in n.names] if isinstance(n, ast.Import)
                                 else [n.module or ""] if not n.level else [])} - {"", "shelfkit"})
    return {"id": app_id, "title": given.get("title") or app_id, "description": given.get("description", ""),
            "icon": given.get("icon"), "missing": [n for n in needs if not _importable(n)]}


def _importable(name: str) -> bool:
    try:
        return importlib.util.find_spec(name) is not None
    except (ImportError, ValueError):
        return False


def _text(data: bytes) -> str | None:
    if len(data) > MAX_TEXT or b"\0" in data:
        return None
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError:
        return None


def _sha(data: bytes) -> str:
    return hashlib.sha1(data).hexdigest()


def _keep(job: dict) -> str:
    with _lock:
        jid = uuid.uuid4().hex
        _jobs[jid] = job
        for old in list(_jobs)[:-JOBS_KEEP]:
            del _jobs[old]
        return jid


def _take(jid: str, kind: str) -> dict:
    job = _jobs.get(str(jid or ""))
    if job is None or job["kind"] != kind:
        raise InstallError("That was a while ago. Look the app up again.")
    return job


# ── install ──────────────────────────────────────────────────────────────────
def look(host, url: str, ref: str = "", path: str = "") -> dict:
    """The apps in a repository (or in one folder of it), to choose from. Installs nothing."""
    commit, found = _fetch(url, ref)
    inside = {w: a for w, a in found.items() if not path or w == path or w.startswith(path + "/")}
    apps, notes = {}, []
    for where, a in inside.items():
        if "problem" in a:
            notes.append(f"{where or 'The top folder'}: {a['problem']}")
        elif a["manifest"]["id"] in apps:
            notes.append(f"{where}: a second app called {a['manifest']['id']}")
        elif len(apps) < MAX_APPS:
            apps[a["manifest"]["id"]] = {"path": where, **a}
    if not apps and not notes:
        raise InstallError("There is no ShelfKit app " + (f"in {path} of that repository" if path else "in that repository")
                           + " (a folder with an app.py).")
    jid = _keep({"kind": "install", "url": url, "ref": ref, "commit": commit, "apps": apps})
    return {"ok": True, "job": jid, "url": url, "ref": ref, "commit": commit, "notes": notes[:8], "apps": [
        {**a["manifest"], "path": a["path"], "names": sorted(a["files"]), "size": sum(map(len, a["files"].values())),
         "installed": app_id in host.loaded or (host.root / app_id).exists(),
         "files": [{"name": n, "text": t} for n, b in sorted(a["files"].items(), key=lambda x: (x[0] != "app.py", x[0]))
                   if (t := _text(b)) is not None]}
        for app_id, a in apps.items()]}


def _write(folder: Path, name: str, data: bytes) -> None:
    target = folder / name
    target.parent.mkdir(parents=True, exist_ok=True)
    fresh = target.with_name(target.name + ".new")
    fresh.write_bytes(data)
    os.replace(fresh, target)


def _set(host, key: str, app_id: str, value) -> None:
    """One app's entry in a settings document; None removes it."""
    doc = dict(host.store.setting(key, {}) or {})
    doc.pop(app_id, None)
    if value is not None:
        doc[app_id] = value
    host.store.set_setting(key, doc)


def _snapshot(manifest: dict) -> dict:
    return {"title": manifest["title"], "description": manifest["description"], "icon": manifest["icon"],
            "at": time.time()}


def _source(job: dict, app: dict) -> dict:
    return {"url": job["url"], "ref": job["ref"], "path": app["path"], "commit": job["commit"], "at": time.time(),
            "files": {n: _sha(b) for n, b in app["files"].items()}}


def install(host, jid: str, app_id: str) -> dict:
    """Write the app to inkapps/<id>/, disabled: none of its code runs until it is enabled."""
    with _lock:
        job = _take(jid, "install")
        app = job["apps"].get(str(app_id))
        if app is None:
            raise InstallError(f"no app {app_id!r} in that repository")
        folder = host.root / app_id
        if folder.exists() or app_id in host.loaded:
            raise InstallError(f"inkapps/{app_id}/ already exists. Remove that app first.")
        fresh = host.root / f".installing-{app_id}"             # the loader skips names with a dot
        shutil.rmtree(fresh, ignore_errors=True)
        try:
            for name, data in app["files"].items():
                _write(fresh, name, data)
            _set(host, DISABLED_KEY, app_id, _snapshot(app["manifest"]))    # before it can be imported
            fresh.rename(folder)
        except OSError as exc:
            shutil.rmtree(fresh, ignore_errors=True)
            _set(host, DISABLED_KEY, app_id, None)
            raise InstallError(f"could not write inkapps/{app_id}/: {exc}") from exc
        _set(host, INSTALLED_KEY, app_id, time.time())
        _set(host, SOURCES_KEY, app_id, _source(job, app))
        with host._lock:
            host.loaded = {**host.loaded, app_id: LoadedApp(app_id, folder, None, None, True)}
        host._log(app_id, f"installed from {job['url']} at {job['commit'][:8]}, disabled")
        return {"ok": True, "id": app_id}


# ── update ───────────────────────────────────────────────────────────────────
def _read(path: Path) -> bytes | None:
    try:
        return path.read_bytes()
    except OSError:
        return None


def check_update(host, app_id: str) -> dict:
    """What the newest version would change. Changes nothing here."""
    source = (host.store.setting(SOURCES_KEY, {}) or {}).get(app_id)
    item = host.loaded.get(app_id)
    if source is None or item is None:
        raise InstallError(f"{app_id} was not installed from a repository, so there is nothing to update from.")
    commit, found = _fetch(source["url"], source["ref"])
    app = found.get(source["path"])
    if app is None:
        raise InstallError(f"The repository has no app in {source['path'] or 'its top folder'} any more.")
    if "problem" in app:
        raise InstallError(f"The newest version cannot be used: {app['problem']}")
    if app["manifest"]["id"] != app_id:
        raise InstallError(f"The newest version is called {app['manifest']['id']}, not {app_id}.")
    had, new = source["files"], app["files"]
    here = {n: _read(item.path / n) for n in {*had, *new}}
    edited = sorted(n for n, b in here.items() if (b is not None and _sha(b) != had.get(n)) or (b is None and n in had))
    changes = []
    for name in sorted({*had, *new}, key=lambda n: (n != "app.py", n)):
        if name in new and had.get(name) == _sha(new[name]):
            continue                                            # the author did not touch it
        now = here[name]
        if now == new.get(name):
            continue                                            # already so
        kind = "removed" if name not in new else "added" if now is None else "changed"
        a, b = _text(now or b""), _text(new.get(name, b""))
        diff = "" if a is None or b is None else "\n".join(list(difflib.unified_diff(
            a.splitlines(), b.splitlines(), "now", "new", lineterm=""))[:DIFF_LINES])
        changes.append({"name": name, "kind": kind, "diff": diff, "edited": name in edited})
    jid = _keep({"kind": "update", "url": source["url"], "ref": source["ref"], "commit": commit, "id": app_id,
                 "app": {"path": source["path"], **app}, "changes": changes}) if changes else None
    return {"ok": True, "job": jid, "id": app_id, "current": not changes, "changes": changes, "edited": edited,
            "commit": commit, "was": source["commit"], "missing": app["manifest"]["missing"]}


def update(host, jid: str) -> dict:
    """Write the changes check_update listed, after a checkpoint. Stored data and files the
    author did not change stay. {ok, error (the app did not load), pushed}."""
    with _lock:
        job = _take(jid, "update")
        app_id, app = job["id"], job["app"]
        item = host.loaded.get(app_id)
        if item is None:
            raise InstallError(f"no app {app_id!r}")
        develop.checkpoint(host, app_id, f"before: update to {job['commit'][:8]}")
        with host._app_lock(app_id):
            try:
                for change in job["changes"]:
                    if change["kind"] == "removed":
                        (item.path / change["name"]).unlink(missing_ok=True)
                    else:
                        _write(item.path, change["name"], app["files"][change["name"]])
            except OSError as exc:
                raise InstallError(f"could not write {change['name']}: {exc}. The version from before is a "
                                   "checkpoint on the Develop screen.") from exc
        _jobs.pop(jid, None)
        _set(host, SOURCES_KEY, app_id, _source(job, app))
        host._log(app_id, f"updated to {job['commit'][:8]}")
        error, pushed = None, 0
        if item.disabled:
            _set(host, DISABLED_KEY, app_id, _snapshot(app["manifest"]))
        else:
            fresh = load_app(item.path)
            with host._lock:
                host.loaded = {**host.loaded, app_id: fresh}
            error = fresh.error
            if error:
                host._log(app_id, f"load failed: {error}")
            else:
                pushed = sum(bool(host.refresh(b["hex_id"]).get("pushed"))
                             for b in host.store.app_bindings() if b["app_id"] == app_id)
        return {"ok": True, "id": app_id, "error": error, "pushed": pushed}


# ── remove ───────────────────────────────────────────────────────────────────
def remove(host, app_id: str) -> dict:
    """Stop the app everywhere and move its folder (code and data) to data/removed-apps/.
    Its variables and secrets are deleted from the server."""
    with _lock:
        item = host.loaded.get(app_id)
        if item is None:
            raise InstallError(f"no app {app_id!r}")
        stopped = host.disable(app_id).get("stopped", [])
        with host._lock:
            st = host._stores.pop(app_id, None)
        if st is not None:
            st.close()                                          # Windows moves no open file
        kept = host.image_dir.parent / "removed-apps" / f"{app_id}-{time.strftime('%Y%m%d-%H%M%S')}-{uuid.uuid4().hex[:4]}"
        kept.parent.mkdir(parents=True, exist_ok=True)
        try:
            item.path.rename(kept)
        except OSError as exc:
            raise InstallError(f"inkapps/{app_id}/ is in use, so it stays, disabled ({exc}).") from exc
        for key in (DISABLED_KEY, INSTALLED_KEY, ORIENT_KEY, SOURCES_KEY, appsettings.KEY):
            _set(host, key, app_id, None)
        with host._lock:
            host.loaded = {k: v for k, v in host.loaded.items() if k != app_id}
        host._log(app_id, f"removed; kept in {kept}")
        return {"ok": True, "stopped": stopped, "kept": str(kept)}
