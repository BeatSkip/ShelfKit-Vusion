#!/usr/bin/env python3
"""Build every firmware target into ready-to-flash Intel HEX files.

    python ShelfKit-Firmware/tooling/build-all.py
    python ShelfKit-Firmware/tooling/build-all.py --version 1.2.0
    python ShelfKit-Firmware/tooling/build-all.py --targets europa,bootloader
    python ShelfKit-Firmware/tooling/build-all.py --targets io,ganymede,saturn   # the other tags
    python ShelfKit-Firmware/tooling/build-all.py --bump          # patch + 1 (or minor/major)
    python ShelfKit-Firmware/tooling/build-all.py --set 1.0.0
    python ShelfKit-Firmware/tooling/build-all.py --targets europa,bootloader \\
        --define SHELF_LOG_UART=1 --out Release/debug-log     # a tag with its serial log on

Each target is built from its own ``sdcc-project.json`` (the SDCC-MDF project format)
and the board definition it names:

* ``build.flags`` of the project (the bootloader's ``-Wl-bHOME=0xd800`` lives there),
* CPU, memory model and the IRAM/XRAM/code sizes from the board JSON in
  ``ShelfKit-Firmware/boards/`` whose ``build.mcu`` is the project's ``board``,
* ``sources`` (directories are walked for ``.c`` and ``.asm``), plus the ``inc``
  folder of every source directory as an include path,
* ``includes``, ``libraries`` (every ``*.lib`` in the listed folders) and
  ``build.output_name``.

The build happens in a temporary directory; the results land in ``Release/`` at the
repository root. Names are stable: ``<target>-latest.hex``, or
``<target>-<version>.hex`` when ``--version`` is given, with the ``.map`` beside it
(which is where you check the placement). Old ``.hex``/``.map`` files in the output
folder are removed first, so a stale build cannot be flashed by mistake and the
folder never accumulates copies. Nothing in ``build/`` is touched, so a VS Code
build and this script never fight over object files.

Version stamping: ``ShelfKit-Firmware/version.json`` holds major.minor.patch and a build
counter. Every successful run adds 1 to the build counter; ``--bump`` (``patch`` by default,
or ``minor`` / ``major``) raises the version first and resets the lower parts;
``--set X.Y.Z`` sets it outright. A build is named ``version-build``, like ``1.0.0-5``,
everywhere it appears. ``--no-record`` builds without touching either file (a compile
check); never undo a build by restoring version.json from git - that also throws away
any ``--bump`` made since the last commit.
The numbers are compiled into every target (SHELF_FW_MAJOR/MINOR/PATCH/BUILD, see
common/shelflink/inc/shelfver.h), and a line with the version, build, git commit
and the hash of each image is appended to ``ShelfKit-Firmware/build-log.md`` - that file is
how you find out what a tag with a given version/build is actually running.

Targets, by fleet name (Documentation/fleet/README.md; the folder under ShelfKit-Firmware/ in
brackets, and the folder path works as a target name too, e.g. ``--targets probes/galileo``):

* ``europa`` (jupiter/europa: the AX8052F143 Vusion label), ``galileo`` (probes/galileo: its
  hub) and ``bootloader`` (platform/ax8052/bootloader): SDCC. ``all`` (the default) is these three.
* ``io`` (jupiter/io: the TI CC2510 G1 label), ``io-probe`` (jupiter/io-probe: its pin finder),
  ``mariner`` (probes/mariner: the 2.4 GHz hub on a CC2510 adapter) and ``juno`` (probes/juno:
  the 802.15.4 hub on a CC2531 USB stick, for EFR32 tags): SDCC, from their own board file.
* ``saturn`` (saturn/zbs243: the SoluM label with the ZBS243): SDCC, from its own board file.
* ``ganymede`` (jupiter/ganymede: the EFR32FG22 label): the Arm GNU toolchain, read from the
  project's ``gcc-project.json`` instead of ``sdcc-project.json``.
* ``voyager`` (probes/voyager: the RP2350 hub with a CC2500 and a CC1101 on SPI): the Pico SDK
  2.x with CMake and Ninja. The SDK comes from ``PICO_SDK_PATH`` or the newest
  ``~/.pico-sdk/sdk/<version>``, picotool from ``picotool_DIR`` or ``~/.pico-sdk/picotool/<version>``.
  Writes a ``.uf2`` (drag onto the RP2350's USB drive) beside the ``.hex``.
* ``hubble`` (telescopes/hubble: WCH CH552T + INA219 USB CDC power analyzer): SDCC, from its own
  board file.
* ``portable-ganymede`` (ShelfKit-Portable/firmware/ganymede: Ganymede plus Bluetooth for the
  phone app). Same board, board ID and bootloader as ``ganymede``, so either can replace the
  other over the air.
* ``every``: all of the above.

The names before the fleet layout (``axsem``, ``axsem-hub``, ``texas``, ``silabs``, ``solum``,
``g1probe``, ``texas-hub``, ``texas-hub-cc2531``, ``rp2350-hub``, ``power-meter``) still work.

Release files are ``shelfkit-<target>`` (``-latest.hex`` or ``-<version>.hex``), the bootloader
``shelfkit-ax8052-bootloader``, plus ``shelfkit-europa-full`` for the bootloader + label bundle.

Only the release files of the targets being built are replaced; building ``io`` leaves
the Europa files in ``Release/`` alone.

Requires SDCC on ``PATH`` or in its default Windows install; ``ganymede`` also needs
``arm-none-eabi-gcc`` (on ``PATH``, an Arm GNU Toolchain install or Simplicity Studio's).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime
from pathlib import Path

HERE = Path(__file__).resolve().parent
FIRMWARE = HERE.parent
REPO = FIRMWARE.parent
DEFAULT_OUT = REPO / "Release"
VERSION_FILE = FIRMWARE / "version.json"
BUILD_LOG = FIRMWARE / "build-log.md"
BOARDS = FIRMWARE / "boards"            # board definitions, by build.mcu id
SDCC_DIRS = [Path(r"C:\Program Files\SDCC\bin"), Path(r"C:\Program Files (x86)\SDCC\bin")]
SOURCE_SUFFIXES = {".c", ".asm", ".s", ".S"}
# the name you pass to --targets -> folder under ShelfKit-Firmware/. The fleet names
# (Documentation/fleet/README.md): moons are tag firmwares, probes hubs, telescopes tools.
TARGETS = {"europa": "jupiter/europa", "io": "jupiter/io", "io-probe": "jupiter/io-probe",
           "ganymede": "jupiter/ganymede", "saturn": "saturn/zbs243",
           "galileo": "probes/galileo", "juno": "probes/juno", "voyager": "probes/voyager",
           "mariner": "probes/mariner", "hubble": "telescopes/hubble",
           "bootloader": "platform/ax8052/bootloader",
           "ganymede-boot": "platform/efr32xg22/bootloader",
           # ShelfKit-Portable: Bluetooth variants, built from the same sources
           "portable-ganymede": "../ShelfKit-Portable/firmware/ganymede"}
# folder -> release file name: shelfkit-<fleet name>
RELEASE = {folder: f"shelfkit-{name}" for name, folder in TARGETS.items()}
RELEASE["platform/ax8052/bootloader"] = "shelfkit-ax8052-bootloader"
RELEASE["platform/efr32xg22/bootloader"] = "shelfkit-efr32xg22-bootloader"
# the target names before the fleet layout (2026-12-15), and before 2026-11-20
OLD_NAMES = {"axsem": "europa", "texas": "io", "g1probe": "io-probe", "silabs": "ganymede",
             "solum": "saturn", "axsem-hub": "galileo", "texas-hub-cc2531": "juno",
             "rp2350-hub": "voyager", "texas-hub": "mariner", "power-meter": "hubble",
             "vusion": "europa", "hub": "galileo"}
ALIASES = {**OLD_NAMES,
           **{folder: name for name, folder in TARGETS.items()}}
GROUPS = {"all": ["europa", "galileo", "bootloader"], "every": list(TARGETS)}
AXSEM_TAG = TARGETS["europa"]
AXSEM_HUB = TARGETS["galileo"]
AXSEM_BOOT = TARGETS["bootloader"]
EFR32_TAG = TARGETS["ganymede"]
EFR32_BOOT = TARGETS["ganymede-boot"]
EFR32_APP_BASE = 0x4000
EFR32_FLASH_END = 0x40000
ARM_DIRS = [Path(r"C:\Program Files (x86)\Arm GNU Toolchain arm-none-eabi"),
            Path(r"C:\Program Files\Arm GNU Toolchain arm-none-eabi"),
            Path(r"C:\SiliconLabs\SimplicityStudio\v5\developer\toolchains\gnu_arm")]
# shelfota.h OTA_MAX_IMAGE: an application bigger than this cannot be sent over the
# air, even though it still fits when flashed over the wire.
OTA_IMAGE_WINDOW = 0xA7F0


# ── toolchain ──────────────────────────────────────────────────────────────
def find_tool(name: str) -> str:
    found = shutil.which(name)
    if found:
        return found
    for folder in SDCC_DIRS:
        candidate = folder / f"{name}.exe"
        if candidate.is_file():
            return str(candidate)
        candidate = folder / name
        if candidate.is_file():
            return str(candidate)
    raise SystemExit(f"cannot find {name!r}: put SDCC on PATH or install it in {SDCC_DIRS[0].parent}")


def find_arm(name: str) -> str:
    """arm-none-eabi-<name>: on PATH, else the newest Arm GNU Toolchain / Simplicity Studio one."""
    found = shutil.which(f"arm-none-eabi-{name}")
    if found:
        return found
    for base in ARM_DIRS:
        for candidate in sorted(base.glob(f"*/bin/arm-none-eabi-{name}.exe"), reverse=True):
            return str(candidate)
    raise SystemExit(
        f"cannot find arm-none-eabi-{name}: the ganymede target needs the Arm GNU Toolchain.\n"
        "    Install it (winget install Arm.GnuArmEmbeddedToolchain, or from developer.arm.com)\n"
        "    or Simplicity Studio, or put its bin folder on PATH.")


def run(command: list[str], what: str) -> None:
    """Run one toolchain step; on failure print what it said and stop."""
    result = subprocess.run(command, capture_output=True, text=True, errors="replace")
    if result.returncode != 0:
        print(f"\n!!! {what} failed (exit {result.returncode})")
        print("    " + " ".join(command))
        for stream in (result.stdout, result.stderr):
            if stream.strip():
                print("\n".join("    " + line for line in stream.strip().splitlines()[-25:]))
        raise SystemExit(1)


# ── the project definition ─────────────────────────────────────────────────
def load_project(root: Path) -> dict:
    path = root / "sdcc-project.json"
    if not path.is_file():
        raise SystemExit(f"{root} has no sdcc-project.json")
    return json.loads(path.read_text(encoding="utf-8"))


def load_board(root: Path, project: dict) -> dict:
    """The board definition named by the project's ``board`` (its ``build.mcu`` id), from
    ShelfKit-Firmware/boards/ - one file per chip, shared by every target that uses it."""
    wanted = project.get("board")
    for candidate in sorted(BOARDS.glob("*.json")):
        try:
            board = json.loads(candidate.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        if board.get("build", {}).get("mcu") == wanted:
            return board
    raise SystemExit(f"{root.name}: no board definition with build.mcu {wanted!r} in {display(BOARDS)}")


def board_flags(board: dict) -> list[str]:
    build = board.get("build", {})
    memory = build.get("memory", {})
    flags = [f"-m{build.get('cpu', 'mcs51')}"]
    if build.get("memory_model"):
        flags.append(f"--model-{build['memory_model']}")
    for key, option in (("size_iram", "--iram-size"), ("size_xram", "--xram-size"),
                        ("size_code", "--code-size")):
        if memory.get(key) is not None:
            flags += [option, str(memory[key])]
    flags += [str(extra) for extra in build.get("extra_flags") or []]
    return flags


def collect(root: Path, project: dict) -> tuple[list[Path], list[str], list[Path]]:
    """Sources (walked), include paths (with each source dir's inc/) and libraries."""
    sources: list[Path] = []
    includes: list[str] = []
    for entry in project.get("sources") or []:
        path = (root / entry).resolve()
        if path.is_dir():
            for child in sorted(path.rglob("*")):
                if child.is_file() and child.suffix.lower() in SOURCE_SUFFIXES:
                    sources.append(child)
            for inc in (path / "inc", path / "include"):
                if inc.is_dir():
                    includes.append(str(inc))
        elif path.is_file():
            sources.append(path)
        else:
            raise SystemExit(f"{root} lists a source that does not exist: {entry}")

    for entry in project.get("includes") or []:
        path = (root / entry).resolve()
        if not path.is_dir():
            raise SystemExit(f"{root} lists an include folder that does not exist: {entry}")
        includes.append(str(path))

    libraries: list[Path] = []
    for entry in project.get("libraries") or []:
        path = (root / entry).resolve()
        if path.is_dir():
            libraries.extend(sorted(path.glob("*.lib")))
            libraries.extend(sorted(path.glob("*.a")))
        elif path.is_file():
            libraries.append(path)

    # de-duplicate, keep order
    includes = list(dict.fromkeys(includes))
    return sources, includes, libraries


# ── naming ─────────────────────────────────────────────────────────────────
def git(*args: str) -> str:
    try:
        result = subprocess.run(["git", *args], cwd=REPO, capture_output=True, text=True)
    except OSError:
        return ""
    return result.stdout.strip() if result.returncode == 0 else ""


def load_version() -> dict:
    try:
        data = json.loads(VERSION_FILE.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        data = {}
    return {key: int(data.get(key, 0)) for key in ("major", "minor", "patch", "build")}


def bump_version(version: dict, part: str | None, set_to: str | None = None) -> dict:
    """The next build's numbers: build + 1 always, the version only when asked."""
    out = dict(version)
    if set_to:
        out.update(zip(("major", "minor", "patch"), (int(n) for n in set_to.split("."))))
    if part == "major":
        out.update(major=out["major"] + 1, minor=0, patch=0)
    elif part == "minor":
        out.update(minor=out["minor"] + 1, patch=0)
    elif part == "patch":
        out["patch"] += 1
    out["build"] = (out["build"] + 1) & 0xFFFF      # it travels in 16 bits
    return out


def version_text(version: dict) -> str:
    return f"{version['major']}.{version['minor']}.{version['patch']}-{version['build']}"


def version_defines(version: dict) -> list[str]:
    return [f"-DSHELF_FW_MAJOR={version['major']}", f"-DSHELF_FW_MINOR={version['minor']}",
            f"-DSHELF_FW_PATCH={version['patch']}", f"-DSHELF_FW_BUILD={version['build']}"]


def write_build_log(version: dict, results: list[dict], part: str | None) -> None:
    """Remember the build: version.json is the counter, build-log.md the history."""
    VERSION_FILE.write_text(json.dumps(version, indent=2) + "\n", encoding="utf-8")
    commit = git("rev-parse", "--short", "HEAD") or "no-git"
    dirty = bool(git("status", "--porcelain", "--", "ShelfKit-Firmware", "Documentation"))
    if not BUILD_LOG.exists():
        BUILD_LOG.write_text(
            "# Firmware build log\n\n"
            "Appended by `tooling/build-all.py`. `dirty` = the build had uncommitted changes, "
            "so the commit alone does not reproduce it. The hash is the first 16 hex digits of "
            "the SHA-256 of the .hex file.\n\n"
            "| date | version | build | commit | images |\n|---|---|---|---|---|\n",
            encoding="utf-8")
    images = "; ".join(f"{row['target']} {row['sha256']} ({row['bytes']} B)" for row in results)
    note = f" (version bump: {part})" if part else ""
    with BUILD_LOG.open("a", encoding="utf-8") as log:
        log.write(f"| {datetime.now():%Y-%m-%d %H:%M} | {version['major']}.{version['minor']}."
                  f"{version['patch']} | {version['build']} | {commit}{' dirty' if dirty else ''} "
                  f"| {images}{note} |\n")


def find_marker(cells: dict[int, int]) -> tuple[int, int, int, int] | None:
    """The version stamped into an image (shelfver.h), or None: (major, minor, patch, build).

    'SKFW', major, minor, patch, build (LE16), check - 10 bytes summing to 0 mod 256.
    """
    magic = b"SKFW"
    for start in sorted(cells):
        if cells.get(start) != magic[0]:
            continue
        got = [cells.get(start + i) for i in range(10)]
        if None in got:
            continue
        raw = bytes(got)
        if raw[:4] != magic or sum(raw) & 0xFF:
            continue
        return raw[4], raw[5], raw[6], raw[7] | (raw[8] << 8)
    return None


BOARD_HEADER = FIRMWARE / "common" / "shelflink" / "inc" / "shelfboard.h"


def board_ids() -> dict[str, int]:
    """SHELF_BOARD_<NAME> -> id, read from shelfboard.h (the one list of board ids)."""
    text = BOARD_HEADER.read_text(encoding="utf-8")
    return {m.group(1): int(m.group(2), 16)
            for m in re.finditer(r"#define\s+(SHELF_BOARD_\w+)\s+0x([0-9A-Fa-f]{2})\b", text)}


def expected_board(folder: str) -> int | None:
    """The board id a target declares (SHELF_BOARD_ID in its project), or None."""
    root = FIRMWARE / folder
    text = ""
    for name in ("sdcc-project.json", "gcc-project.json", "CMakeLists.txt"):
        if (root / name).is_file():
            text = (root / name).read_text(encoding="utf-8")
            break
    found = re.search(r"SHELF_BOARD_ID=(SHELF_BOARD_\w+|0x[0-9A-Fa-f]{2})", text)
    if not found:
        return None
    value = found.group(1)
    return int(value, 16) if value.startswith("0x") else board_ids().get(value)


def find_board(cells: dict[int, int]) -> int | None:
    """The board id marker (shelfboard.h): 'SKBD', id, id ^ 0xFF. None when absent."""
    magic = b"SKBD"
    for start in sorted(cells):
        if cells.get(start) != magic[0]:
            continue
        got = [cells.get(start + i) for i in range(6)]
        if None in got:
            continue
        raw = bytes(got)
        if raw[:4] == magic and raw[4] ^ raw[5] == 0xFF:
            return raw[4]
    return None


def verify_stamp(rows: list[dict], version: dict) -> bool:
    """Every tag/hub image must carry exactly the numbers this run stamped, and the board id
    its project declares."""
    wanted = (version["major"], version["minor"], version["patch"], version["build"])
    good = True
    for row in rows:
        if row["target"] in (AXSEM_BOOT, EFR32_BOOT):
            continue                    # bootloaders have no SKFW/SKBD version of their own
        cells = read_hex(row["hex"])
        found = find_marker(cells)
        if found != wanted:
            print(f"\n!!! {row['hex'].name}: version marker is {found}, expected {wanted}")
            good = False
        board, want_board = find_board(cells), expected_board(row["target"])
        if want_board is None or board != want_board:
            print(f"\n!!! {row['hex'].name}: board id marker is "
                  f"{'none' if board is None else f'0x{board:02X}'}, the project declares "
                  f"{'none' if want_board is None else f'0x{want_board:02X}'} (SHELF_BOARD_ID)")
            good = False
    return good


def build_stem(name: str, version: str | None) -> str:
    """``<name>-<version>``, or ``<name>-latest`` when no version was given."""
    return f"{name}-{version}" if version else f"{name}-latest"


def slug(name: str) -> str:
    """probes/galileo -> shelfkit-galileo: the release name of a target folder (RELEASE), not
    build.output_name (the label and the hub both call their build 'firmware')."""
    return RELEASE.get(name) or re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-")


def display(path: Path) -> str:
    """Repo-relative when possible - --out may point anywhere."""
    try:
        return str(path.relative_to(REPO))
    except ValueError:
        return str(path)


def mem_usage(map_mem: Path) -> str:
    """'code 37866/59389, xram 1047/8192' from the .mem report, when it exists."""
    try:
        text = map_mem.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""
    code = re.search(r"ROM/EPROM/FLASH\s+0x[0-9A-Fa-f]+\s+0x[0-9A-Fa-f]+\s+(\d+)\s+(\d+)", text)
    xram = re.search(r"EXTERNAL RAM\s+0x[0-9A-Fa-f]+\s+0x[0-9A-Fa-f]+\s+(\d+)\s+(\d+)", text)
    parts = []
    if code:
        parts.append(f"code {code.group(1)}/{code.group(2)}")
    if xram:
        parts.append(f"xram {xram.group(1)}/{xram.group(2)}")
    return ", ".join(parts)


def stale_files(out_dir: Path, folder: str) -> list[Path]:
    """This target's earlier release files: <slug>-latest / <slug>-<version>, .hex and .map.
    Another target whose name starts the same (shelfkit-galileo) is not matched."""
    pattern = re.compile(rf"^{re.escape(slug(folder))}-(latest|\d[\w.\-]*)\.(hex|map|uf2)$")
    return [path for path in out_dir.iterdir() if path.is_file() and pattern.match(path.name)]


def is_arm(folder: str) -> bool:
    return (FIRMWARE / folder / "gcc-project.json").is_file()


def is_pico(folder: str) -> bool:
    """A Pico SDK (CMake) project: an RP2350 target."""
    return (FIRMWARE / folder / "pico_sdk_import.cmake").is_file()


def _newest_dir(parent: Path) -> Path | None:
    def key(path: Path) -> tuple:
        return tuple(int(n) for n in re.findall(r"\d+", path.name))
    found = [p for p in parent.iterdir() if p.is_dir()] if parent.is_dir() else []
    return max(found, key=key) if found else None


def find_pico() -> dict[str, str]:
    """cmake, ninja, the Pico SDK (2.x) and picotool, or SystemExit naming what is missing."""
    import os
    home = Path.home() / ".pico-sdk"
    def major(path: str) -> int:
        try:
            text = (Path(path) / "pico_sdk_version.cmake").read_text(encoding="utf-8")
        except OSError:
            return 0
        found = re.search(r"PICO_SDK_VERSION_MAJOR\s+(\d+)", text)
        return int(found.group(1)) if found else 0

    # PICO_SDK_PATH often still names a 1.x install, which cannot build for the RP2350
    candidates = [os.environ.get("PICO_SDK_PATH") or "", str(_newest_dir(home / "sdk") or "")]
    sdk = next((c for c in candidates if c and major(c) >= 2), "")
    if not sdk:
        raise SystemExit("cannot find the Pico SDK 2.x: set PICO_SDK_PATH or clone it into "
                         f"{home / 'sdk' / '<version>'} (with lib/tinyusb)")
    picotool = os.environ.get("picotool_DIR")
    if not picotool:
        newest = _newest_dir(home / "picotool")
        picotool = str(newest / "picotool") if newest else ""
    cmake = shutil.which("cmake")
    ninja = shutil.which("ninja")
    if not ninja:
        candidates = sorted(Path(r"C:\Program Files\Raspberry Pi").glob("Pico SDK v*/ninja/ninja.exe"))
        candidates += sorted(home.glob("ninja/*/ninja.exe"))
        ninja = str(candidates[-1]) if candidates else None
    if not cmake or not ninja:
        raise SystemExit("the voyager target needs cmake and ninja on PATH")
    return {"sdk": sdk, "picotool": picotool, "cmake": cmake, "ninja": ninja}


# ── one Pico SDK (CMake) target ────────────────────────────────────────────
def build_pico_target(folder: str, out_dir: Path, version: str | None,
                      stamp: list[str] | None = None, extra: list[str] | None = None) -> dict:
    """Configures and builds in <target>/build (git-ignored), then copies the .uf2 and an
    Intel HEX of the .elf (for the version check) to the output folder."""
    root = FIRMWARE / folder
    tools = find_pico()
    work = root / "build"
    print(f"\n=== {folder}  (Pico SDK {tools['sdk']}, cmake + ninja) ===")
    configure = [tools["cmake"], "-S", str(root), "-B", str(work), "-G", "Ninja",
                 f"-DCMAKE_MAKE_PROGRAM={tools['ninja']}", f"-DPICO_SDK_PATH={tools['sdk']}",
                 *(stamp or []), f"-DHUB_DEFINES={';'.join(extra or [])}"]
    if tools["picotool"]:
        configure.append(f"-Dpicotool_DIR={tools['picotool']}")
    run(configure, "cmake configure")
    run([tools["ninja"], "-C", str(work)], "ninja")
    elfs = [p for p in work.glob("*.elf")]
    if len(elfs) != 1:
        raise SystemExit(f"{work}: expected one .elf, found {[p.name for p in elfs]}")
    elf = elfs[0]
    hex_file = out_dir / f"{build_stem(slug(folder), version)}.hex"
    uf2 = hex_file.with_suffix(".uf2")
    run([find_arm("objcopy"), "-O", "ihex", str(elf), str(hex_file)], "objcopy")
    shutil.copyfile(elf.with_suffix(".uf2"), uf2)
    if elf.with_suffix(".elf.map").is_file():
        shutil.copyfile(elf.with_suffix(".elf.map"), hex_file.with_suffix(".map"))
    sized = subprocess.run([find_arm("size"), str(elf)], capture_output=True, text=True)
    code, usage = 0, ""
    try:
        text, data, bss = (int(v) for v in sized.stdout.splitlines()[1].split()[:3])
        code = text + data
        usage = f"flash {code}, ram {data + bss}"
    except (IndexError, ValueError):
        pass
    digest = hashlib.sha256(uf2.read_bytes()).hexdigest()[:16]
    print(f"  -> {display(uf2)}  {uf2.stat().st_size} bytes  sha256:{digest}  {usage}")
    return {"target": folder, "hex": hex_file, "bytes": uf2.stat().st_size, "sha256": digest,
            "usage": usage, "code": code}


# ── one Arm (GCC) target ───────────────────────────────────────────────────
def build_arm_target(folder: str, out_dir: Path, version: str | None,
                     stamp: list[str] | None = None, extra: list[str] | None = None) -> dict:
    """A Cortex-M target: gcc-project.json lists cflags, ldflags, the linker script, sources
    and includes the same way sdcc-project.json does."""
    root = FIRMWARE / folder
    project = json.loads((root / "gcc-project.json").read_text(encoding="utf-8"))
    sources, includes, libs = collect(root, project)
    build = project.get("build") or {}
    name = build.get("output_name") or "firmware"
    cflags = [str(f) for f in project.get("cflags") or []]
    defines = [f"-D{d}" for d in project.get("defines") or []] + list(stamp or []) + [f"-D{d}" for d in extra or []]
    include_flags = [f"-I{inc}" for inc in includes]
    script = (root / project["linker_script"]).resolve()
    gcc, objcopy, size_tool = find_arm("gcc"), find_arm("objcopy"), find_arm("size")
    work = Path(tempfile.mkdtemp(prefix=f"sk-build-{name}-"))
    try:
        print(f"\n=== {folder}  ({name}, {len(sources)} sources, {Path(gcc).name}) ===")
        objects: list[Path] = []
        for index, source in enumerate(sources, 1):
            relative = source.relative_to(root) if root in source.parents else source.name
            obj = work / f"{index:03d}-{source.stem}.o"
            run([gcc, *cflags, *defines, *include_flags, "-c", str(source), "-o", str(obj)],
                f"compile {relative}")
            objects.append(obj)
            print(f"  {str(relative):<52} ok")
        elf = work / f"{name}.elf"
        map_tmp = work / f"{name}.map"
        run([gcc, *cflags, *[str(f) for f in project.get("ldflags") or []], f"-T{script}",
             f"-Wl,-Map={map_tmp}", *map(str, objects), *map(str, libs), "-o", str(elf)], "link")
        hex_file = out_dir / f"{build_stem(slug(folder), version)}.hex"
        if hex_file.exists():
            hex_file.unlink()
        run([objcopy, "-O", "ihex", str(elf), str(hex_file)], "objcopy")
        shutil.copyfile(map_tmp, hex_file.with_suffix(".map"))
        sized = subprocess.run([size_tool, str(elf)], capture_output=True, text=True)
        code = usage = 0
        try:
            text, data, bss = (int(v) for v in sized.stdout.splitlines()[1].split()[:3])
            code = text + data
            usage = f"flash {code}/{project.get('flash_size', 0)}, ram {data + bss}/{project.get('ram_size', 0)}"
        except (IndexError, ValueError):
            usage = ""
        digest = hashlib.sha256(hex_file.read_bytes()).hexdigest()[:16]
        size = hex_file.stat().st_size
        print(f"  -> {display(hex_file)}  {size} bytes  sha256:{digest}  {usage}")
        return {"target": folder, "hex": hex_file, "bytes": size, "sha256": digest,
                "usage": usage or "", "code": code}
    finally:
        shutil.rmtree(work, ignore_errors=True)


# ── one target ─────────────────────────────────────────────────────────────
def build_target(folder: str, out_dir: Path, version: str | None, clean: bool,
                 stamp: list[str] | None = None, extra: list[str] | None = None) -> dict:
    if is_pico(folder):
        return build_pico_target(folder, out_dir, version, stamp, extra)
    if is_arm(folder):
        return build_arm_target(folder, out_dir, version, stamp, extra)
    root = FIRMWARE / folder
    project = load_project(root)
    board = load_board(root, project)
    sources, includes, libraries = collect(root, project)

    build = project.get("build") or {}
    name = build.get("output_name") or "firmware"
    flags = board_flags(board) + [str(flag) for flag in build.get("flags") or []]
    defines = [f"-D{d}" for d in project.get("defines") or []] + list(stamp or []) + [f"-D{d}" for d in extra or []]
    include_flags = [f"-I{inc}" for inc in includes]

    sdcc = find_tool("sdcc")
    work = Path(tempfile.mkdtemp(prefix=f"sk-build-{name}-"))
    try:
        print(f"\n=== {folder}  ({name}, {len(sources)} sources) ===")
        objects: list[Path] = []
        for index, source in enumerate(sources, 1):
            relative = source.relative_to(root) if root in source.parents else source.name
            obj = work / f"{index:03d}-{source.stem}.rel"
            if source.suffix.lower() in (".asm", ".s"):
                run([find_tool("sdas8051"), "-plosgffw", str(obj), str(source)],
                    f"assemble {relative}")
            else:
                run([sdcc, *flags, *defines, *include_flags, "-c", str(source), "-o", str(obj)],
                    f"compile {relative}")
            objects.append(obj)
            print(f"  {str(relative):<52} ok")

        ihx = work / f"{name}.ihx"
        run([sdcc, *flags, *defines, *include_flags, *map(str, objects), *map(str, libraries),
             "-o", str(ihx)], "link")
        hex_file = out_dir / f"{build_stem(slug(folder), version)}.hex"
        if hex_file.exists():
            hex_file.unlink()       # re-running replaces that day's file, never appends
        packed = subprocess.run([find_tool("packihx"), str(ihx)], capture_output=True, text=True)
        if packed.returncode != 0 or not packed.stdout.strip():
            print(f"\n!!! packihx failed for {name}")
            print(packed.stderr.strip())
            raise SystemExit(1)
        hex_file.write_text(packed.stdout, encoding="utf-8")

        # the .map explains the placement (and the .mem the budget); keep both next door
        map_file = hex_file.with_suffix(".map")
        source_map = ihx.with_suffix(".map")
        if source_map.is_file():
            shutil.copyfile(source_map, map_file)
        usage = mem_usage(ihx.with_suffix(".mem"))
        digest = hashlib.sha256(hex_file.read_bytes()).hexdigest()[:16]
        size = hex_file.stat().st_size
        print(f"  -> {display(hex_file)}  {size} bytes  sha256:{digest}  {usage}")
        code = 0
        if usage:
            try:
                code = int(usage.split()[1].split("/")[0]) if usage.startswith("code ") else 0
            except (IndexError, ValueError):
                code = 0
        return {"target": folder, "hex": hex_file, "bytes": size, "sha256": digest,
                "usage": usage, "code": code}
    finally:
        shutil.rmtree(work, ignore_errors=True)


# ── one HEX with both images in it ─────────────────────────────────────────
# Where the bootloader's own code lives; keep in sync with -Wl-bHOME in the
# platform/ax8052/bootloader project and with `_jmp_vector` in its main.c.
BOOT_BASE = 0xD800
APP_VECTOR = 0xD7FE


def read_hex(path: Path) -> dict[int, int]:
    """Intel HEX -> {address: byte}. Gaps stay gaps; nothing is filled in."""
    cells: dict[int, int] = {}
    base = 0
    for number, line in enumerate(path.read_text(encoding="ascii", errors="replace").splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        if not line.startswith(":"):
            raise SystemExit(f"{path}:{number}: not an Intel HEX record")
        raw = bytes.fromhex(line[1:])
        if sum(raw) & 0xFF:
            raise SystemExit(f"{path}:{number}: bad checksum")
        count, addr, rtype = raw[0], (raw[1] << 8) | raw[2], raw[3]
        payload = raw[4:4 + count]
        if rtype == 0x00:
            for i, byte in enumerate(payload):
                at = base + addr + i
                if at in cells and cells[at] != byte:
                    raise SystemExit(f"{path}:{number}: 0x{at:04X} appears twice with different data")
                cells[at] = byte
        elif rtype == 0x01:
            break
        elif rtype == 0x02:
            base = ((payload[0] << 8) | payload[1]) << 4
        elif rtype == 0x04:
            base = ((payload[0] << 8) | payload[1]) << 16
    return cells


def hex_runs(addresses: list[int]) -> list[tuple[int, int]]:
    """Sorted addresses -> the contiguous [start, end] runs they form."""
    runs: list[tuple[int, int]] = []
    for addr in addresses:
        if runs and addr == runs[-1][1] + 1:
            runs[-1] = (runs[-1][0], addr)
        else:
            runs.append((addr, addr))
    return runs


def write_hex(cells: dict[int, int], record: int = 16) -> str:
    """{address: byte} -> Intel HEX, ascending, one record per 16-byte slice of a run.
    Emits Extended Linear Address (type 04) records whenever the upper 16 bits change."""
    out = []
    cur_hi = 0
    for start, end in hex_runs(sorted(cells)):
        addr = start
        while addr <= end:
            hi = addr >> 16
            if hi != cur_hi:
                ela = bytes([0x02, 0x00, 0x00, 0x04, (hi >> 8) & 0xFF, hi & 0xFF])
                out.append(":" + (ela + bytes([(-sum(ela)) & 0xFF])).hex().upper())
                cur_hi = hi
            # Never cross a 64 KB boundary within a single data record
            max_in_seg = ((hi + 1) << 16) - addr
            n = min(record, end - addr + 1, max_in_seg)
            data = bytes(cells[a] for a in range(addr, addr + n))
            body = bytes([n, (addr >> 8) & 0xFF, addr & 0xFF, 0x00]) + data
            out.append(":" + (body + bytes([(-sum(body)) & 0xFF])).hex().upper())
            addr += n
    out.append(":00000001FF")
    return "\n".join(out) + "\n"


def bundle_efr32(tag_hex: Path, boot_hex: Path, out_dir: Path, version: str | None) -> Path:
    """Merge the 16 KB EFR32FG22 bootloader (0x0000..0x3FFF) and Ganymede app (0x4000+)."""
    boot = read_hex(boot_hex)
    app = read_hex(tag_hex)
    if not boot or not app:
        raise SystemExit("empty EFR32 bootloader or app hex")
    if max(boot) >= EFR32_APP_BASE:
        raise SystemExit(f"{boot_hex}: bootloader runs past 0x{EFR32_APP_BASE:04X}")
    if min(app) < EFR32_APP_BASE or max(app) >= EFR32_FLASH_END:
        raise SystemExit(f"{tag_hex}: app must lie inside 0x{EFR32_APP_BASE:04X}..0x{EFR32_FLASH_END - 1:05X}")
    sp = sum(app.get(EFR32_APP_BASE + i, 0) << (8 * i) for i in range(4))
    reset = sum(app.get(EFR32_APP_BASE + 4 + i, 0) << (8 * i) for i in range(4))
    if not (0x20000000 <= sp <= 0x20008000 and EFR32_APP_BASE <= reset < EFR32_FLASH_END and (reset & 1)):
        raise SystemExit(f"{tag_hex}: invalid Cortex-M vectors at 0x{EFR32_APP_BASE:04X} (SP=0x{sp:08X} RST=0x{reset:08X})")
    merged = dict(boot)
    merged.update(app)
    name = build_stem(f"{slug(EFR32_TAG)}-full", version)
    target = out_dir / f"{name}.hex"
    target.write_text(write_hex(merged), encoding="utf-8")
    print(f"\n=== one HEX for Ganymede bootloader + app ===")
    print(f"  {display(target)}")
    print(f"  bootloader 0x0000..0x{max(boot):04X}  ({len(boot)} bytes)")
    print(f"  application 0x{min(app):04X}..0x{max(app):05X}  ({len(app)} bytes, SP=0x{sp:08X} RST=0x{reset:08X})")
    return target


def bundle(tag_hex: Path, boot_hex: Path, out_dir: Path, version: str | None) -> Path:
    """Merge the bootloader and the application into the HEX one flash run needs.

    Two things make this more than a concatenation:

    * Address 0x0000 belongs to the *bootloader's* reset jump, not the
      application's: the application's own three bytes are dropped, otherwise
      flashing both would leave the chip booting straight into the app and the
      bootloader would never run (so no OTA, no serial update path).
    * The application's entry address is installed in the bootloader's jump
      vector at 0xD7FE, exactly as `ota_program()` does after an OTA image - so
      a freshly flashed tag starts its application immediately.
    """
    boot = read_hex(boot_hex)
    app = read_hex(tag_hex)

    if not boot:
        raise SystemExit(f"{boot_hex} is empty")
    if not app:
        raise SystemExit(f"{tag_hex} is empty")
    if app.get(0) != 0x02:
        raise SystemExit(f"{tag_hex}: the application does not start with a reset jump")
    entry = (app[1] << 8) | app[2]
    app = {a: b for a, b in app.items() if a > 2}

    high = max(boot)
    if high >= 0x10000:
        raise SystemExit(f"{boot_hex}: address 0x{high:04X} is not internal flash")
    if min(boot) != 0 or not all(a < 3 or a >= BOOT_BASE for a in boot):
        raise SystemExit(f"{boot_hex}: expected only the vector at 0 and code from 0x{BOOT_BASE:04X}")
    if max(app) >= BOOT_BASE:
        raise SystemExit(f"{tag_hex}: the application runs into the bootloader at 0x{BOOT_BASE:04X}")

    overlap = set(app) & set(boot)
    if overlap:
        raise SystemExit(f"the two images overlap at 0x{min(overlap):04X}")
    if APP_VECTOR in boot or APP_VECTOR in app or APP_VECTOR + 1 in app:
        raise SystemExit(f"the jump vector at 0x{APP_VECTOR:04X} is already occupied")

    merged = dict(boot)
    merged.update(app)
    merged[APP_VECTOR] = entry & 0xFF        # run_application() reads low byte first
    merged[APP_VECTOR + 1] = entry >> 8

    name = build_stem(f"{slug(AXSEM_TAG)}-full", version)
    target = out_dir / f"{name}.hex"
    target.write_text(write_hex(merged), encoding="utf-8")
    print(f"\n=== one HEX for both ===")
    print(f"  {display(target)}")
    print(f"  bootloader 0x{BOOT_BASE:04X}..0x{max(boot):04X}  ({len(boot)} bytes)")
    print(f"  application 0x0003..0x{max(app):04X}  ({len(app)} bytes, entry 0x{entry:04X})")
    print(f"  jump vector 0x{APP_VECTOR:04X} = {entry & 0xFF:02X} {entry >> 8:02X}")
    return target


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--targets", default="all",
                        help="comma separated: " + ", ".join(TARGETS) + ", or all (the Axsem "
                             "tag, hub and bootloader: the default) or every")
    parser.add_argument("--version",
                        help="name the files <target>-<version>.hex (default: <target>-latest.hex)")
    parser.add_argument("--bump", nargs="?", const="patch", choices=["major", "minor", "patch"],
                        help="raise the firmware version first (default part: patch); the build "
                             "number goes up on every run regardless")
    parser.add_argument("--set", dest="set_to", metavar="X.Y.Z",
                        help="set the firmware version outright (the build number still goes up)")
    parser.add_argument("--no-record", action="store_true",
                        help="a throwaway build (a compile check, a test image): stamped with the "
                             "next number but version.json and build-log.md are left alone, so the "
                             "next real build reuses that number. Not with --bump/--set")
    parser.add_argument("--define", action="append", default=[], metavar="NAME[=VALUE]",
                        help="extra -D for every target, e.g. SHELF_LOG_UART=1 (repeatable); "
                             "use it with --out so the normal Release/ is left alone")
    parser.add_argument("--out", default=str(DEFAULT_OUT), help=f"output folder (default {DEFAULT_OUT})")
    parser.add_argument("--clean", action="store_true",
                        help="accepted for compatibility; old .hex/.map are always removed")
    parser.add_argument("--allow-oversize", action="store_true",
                        help="do not fail when the tag image is over the OTA window "
                             "(a wire-only test image; it cannot be sent over the air)")
    parser.add_argument("--no-bundle", action="store_true",
                        help="do not also write the bootloader+application HEX")
    args = parser.parse_args(argv)
    if args.set_to and not re.fullmatch(r"\d{1,3}\.\d{1,3}\.\d{1,3}", args.set_to):
        parser.error("--set wants X.Y.Z, for example 1.0.0")
    if args.no_record and (args.bump or args.set_to):
        parser.error("--no-record would throw the --bump/--set away; build without it")

    wanted: list[str] = []
    for part in (p.strip().lower() for p in args.targets.split(",")):
        if not part:
            continue
        part = ALIASES.get(part, part)
        wanted += GROUPS.get(part, [part])
    unknown = [w for w in wanted if w not in TARGETS]
    if unknown:
        parser.error(f"unknown target(s) {unknown}; pick from {list(TARGETS)} (or their folders "
                     f"{list(TARGETS.values())}), all or every")
    chosen = list(dict.fromkeys(TARGETS[w] for w in wanted))

    # every toolchain first, so a missing one stops the run before anything is deleted
    if any(not is_arm(folder) and not is_pico(folder) for folder in chosen):
        print(f"SDCC {find_tool('sdcc')}")
    if any(is_pico(folder) for folder in chosen):
        try:
            print(f"PICO {find_pico()['sdk']}")
            find_arm("gcc")
        except SystemExit as exc:
            skipped = [folder for folder in chosen if is_pico(folder)]
            chosen = [folder for folder in chosen if not is_pico(folder)]
            if not chosen:
                raise
            print(f"\n!!! skipping {', '.join(skipped)}: {exc}\n")
    if any(is_arm(folder) for folder in chosen):
        try:
            print(f"GCC  {find_arm('gcc')}")
        except SystemExit as exc:
            skipped = [folder for folder in chosen if is_arm(folder)]
            chosen = [folder for folder in chosen if not is_arm(folder)]
            if not chosen:
                raise
            print(f"\n!!! skipping {', '.join(skipped)}: {exc}\n")

    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    # The names are stable, so a leftover build would sit next to the fresh one and invite
    # flashing the wrong file: the chosen targets' old files go (only theirs).
    stale = [path for folder in chosen for path in stale_files(out_dir, folder)]
    if AXSEM_TAG in chosen and AXSEM_BOOT in chosen:
        stale += stale_files(out_dir, f"{slug(AXSEM_TAG)}-full")
    if EFR32_TAG in chosen and EFR32_BOOT in chosen:
        stale += stale_files(out_dir, f"{slug(EFR32_TAG)}-full")
    for path in stale:
        path.unlink()

    print(f"output {out_dir}")
    stamped = bump_version(load_version(), args.bump, args.set_to)
    print(f"firmware version {version_text(stamped)}"
          + (f"  (--bump {args.bump})" if args.bump else ""))
    stamp = version_defines(stamped)
    results = [build_target(folder, out_dir, args.version, args.clean, stamp, args.define) for folder in chosen]
    if not verify_stamp(results, stamped):
        return 1
    print("  version and board id markers in the images: ok")
    if args.no_record:
        print(f"  --no-record: {display(VERSION_FILE)} and {display(BUILD_LOG)} not updated, "
              f"the next build is {version_text(stamped)} again - do not flash this one")
    else:
        write_build_log(stamped, results, args.bump)

    if not args.no_bundle and AXSEM_TAG in chosen and AXSEM_BOOT in chosen:
        by_target = {row["target"]: row["hex"] for row in results}
        try:
            full_hex = bundle(by_target[AXSEM_TAG], by_target[AXSEM_BOOT],
                              out_dir, args.version)
        except SystemExit as exc:
            print(f"\n!!! could not bundle: {exc}")
    if not args.no_bundle and EFR32_TAG in chosen and EFR32_BOOT in chosen:
        by_target = {row["target"]: row["hex"] for row in results}
        try:
            bundle_efr32(by_target[EFR32_TAG], by_target[EFR32_BOOT],
                         out_dir, args.version)
        except SystemExit as exc:
            print(f"\n!!! could not bundle Ganymede: {exc}")

    # The tag image has to fit the OTA window (shelfota.h OTA_MAX_IMAGE), or the fleet can
    # only be updated over the wire. Checked on every build: the margin is printed, and an
    # image that is over makes the build FAIL (exit code 1) unless --allow-oversize says it
    # is a wire-only test image on purpose.
    over_ota = False
    for row in results:
        if row["target"] != AXSEM_TAG or not row.get("code"):
            continue
        if row["code"] > OTA_IMAGE_WINDOW:
            over_ota = True
            print(f"\n!!! the tag image is {row['code']} B, over the {OTA_IMAGE_WINDOW} B OTA window"
                  f" by {row['code'] - OTA_IMAGE_WINDOW} B:")
            print("    it flashes over the wire, but ota-send.py and the server will refuse it.")
            print("    Free space in the application, or move bytes out of it.")
        else:
            print(f"\nOTA size: the tag image is {row['code']} of {OTA_IMAGE_WINDOW} B, "
                  f"{OTA_IMAGE_WINDOW - row['code']} B free")

    if args.no_record:
        print(f"\n=== test build {version_text(stamped)} (not recorded) ===")
    else:
        print(f"\n=== ready to flash: firmware {version_text(stamped)}, logged in {display(BUILD_LOG)} ===")
    for row in results:
        print(f"  {row['hex'].name:<44} {row['bytes']:>8} bytes  {row['usage']}")
    full = locals().get("full_hex")
    hub = next((row["hex"] for row in results if row["target"] == AXSEM_HUB), None)
    if full is not None:
        print(f"\nTag:  python {HERE / 'axsem-flasher.py'} {full} -p COM4")
        print("      (the full image: bootloader + application + the reset vector that")
        print("       points at the bootloader. Flashing shelfkit-europa-latest.hex alone overwrites")
        print("       0x0000 with an ljmp to the application and BYPASSES the bootloader,")
        print("       so OTA updates can never be applied.)")
    if hub is not None:
        print(f"Hub:  python {HERE / 'axsem-flasher.py'} {hub} -p COM4")
    if over_ota and not args.allow_oversize:
        print("\nFAILED: the tag image does not fit the OTA window (see above). "
              "Pass --allow-oversize for a wire-only test image.")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
