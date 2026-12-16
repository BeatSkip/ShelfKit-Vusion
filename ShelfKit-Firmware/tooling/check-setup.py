#!/usr/bin/env python3
"""Check everything ShelfKit needs on this computer, and say how to get what is missing.

    setup.cmd               (Windows)     setup.cmd --install
    sh setup.sh             (Linux/macOS) sh setup.sh --install

Run it through those scripts: they create ``.venv`` with the server's packages first, and
start this file with that Python. Nothing is changed here unless ``--install`` is given.

Only the "Server" part is needed to run ShelfKit. The rest depends on which boards you
build and flash (Documentation/fleet/README.md), so a missing tool there is not an error.
The exit code is 1 only when something the server needs is missing.

The tools are looked up by the code that uses them (build-all.py, shelfkit/flasher.py), so
"ok" here means the build or the Flash screen finds them too.
"""

from __future__ import annotations

import argparse
import importlib.util
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
SERVER = REPO / "ShelfKit-Server"
WINDOWS = os.name == "nt"
LINUX = sys.platform.startswith("linux")

MIN_PYTHON = (3, 10)                        # the anthropic package needs it
SDCC_TESTED = "3.6.0"
GANYMEDE_PART = "efr32fg22c121f256gm40"     # pyOCD's name for Ganymede's chip
GANYMEDE_PACK = "EFR32FG22_DFP"
SMARTRF = Path(r"Texas Instruments\SmartRF Tools\Flash Programmer\bin\SmartRFProgConsole.exe")

OK, OPTIONAL, MISSING = "ok", "--", "MISSING"


class Report:
    def __init__(self) -> None:
        self.failed = 0
        self.absent = 0
        self.installs: list[tuple[str, list[list[str]]]] = []

    def section(self, title: str) -> None:
        print(f"\n{title}")

    def line(self, state: str, name: str, detail: str = "", fix: str = "",
             install: list[list[str]] | None = None) -> None:
        print(f"  [{state:^7}] {name:<22} {detail}".rstrip())
        if fix:
            for text in fix.splitlines():
                print(f"{'':13}{text}")
        if state == MISSING:
            self.failed += 1
        elif state == OPTIONAL:
            self.absent += 1
        if install and state != OK:
            self.installs.append((name, install))


def load(path: Path, name: str):
    """Import a script whose file name has a dash in it."""
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def output(command: list[str], timeout: int = 60) -> str:
    """What a command printed, or "" when it could not run or failed."""
    try:
        done = subprocess.run(command, capture_output=True, text=True, errors="replace",
                              timeout=timeout)
    except (OSError, subprocess.TimeoutExpired):
        return ""
    return done.stdout + done.stderr if done.returncode == 0 else ""


def installed(module: str) -> bool:
    return importlib.util.find_spec(module) is not None


def has_pack(name: str) -> bool:
    """Is this CMSIS pack installed? Asks pyOCD itself: `pyocd pack show` fails on Python 3.15."""
    try:
        from pyocd.target.pack.pack_target import ManagedPacks
        return any(name in pack.pack for pack in ManagedPacks.get_installed_packs())
    except Exception:                       # no pack index yet, or another pyOCD version
        return False


def winget(package: str) -> list[list[str]] | None:
    if not (WINDOWS and shutil.which("winget")):
        return None
    return [["winget", "install", "--id", package, "-e",
             "--accept-package-agreements", "--accept-source-agreements"]]


# ── the server ─────────────────────────────────────────────────────────────
def check_server(report: Report) -> None:
    report.section("Server (needed)")
    version = ".".join(str(n) for n in sys.version_info[:3])
    if sys.version_info >= MIN_PYTHON:
        report.line(OK, "Python", version)
    else:
        report.line(MISSING, "Python", f"{version} is too old",
                    f"Install Python {'.'.join(map(str, MIN_PYTHON))} or newer from https://www.python.org/downloads/")

    requirements = [[sys.executable, "-m", "pip", "install", "-r", str(SERVER / "requirements.txt")]]
    for module, package, what in (("serial", "pyserial", "hub and debug ports"),
                                  ("PIL", "pillow", "images")):
        if installed(module):
            report.line(OK, package, what)
        else:
            report.line(MISSING, package, what, "Run this setup with --install", requirements)
    for module, what in (("anthropic", "Develop screen: Claude"),
                         ("openai", "Develop screen: OpenAI, DeepSeek, Mistral")):
        if installed(module):
            report.line(OK, module, what)
        else:
            report.line(OPTIONAL, module, what, f"pip install {module}   (in .venv)")

    if installed("PIL"):
        check_fonts(report)
    if installed("serial"):
        check_ports(report)
    if LINUX:
        if installed("gpiod"):
            report.line(OK, "gpiod", "--gpio-reset / --gpio-boot on a Raspberry Pi")
        else:
            report.line(OPTIONAL, "gpiod", "only for --gpio-reset / --gpio-boot on a Raspberry Pi",
                        ".venv/bin/python -m pip install gpiod")


def check_fonts(report: Report) -> None:
    from PIL import ImageFont
    sys.path.insert(0, str(SERVER))
    from shelfkit import service_image
    missing = []
    for names in (service_image.MONO_FONTS, service_image.SANS_FONTS, service_image.TEXT_FONTS):
        for name in names:
            try:
                ImageFont.truetype(name, 12)
                break
            except OSError:
                continue
        else:
            missing.append(names[-1])
    if missing:
        report.line(OPTIONAL, "Fonts", f"no {', '.join(missing)}: text on tags will look rough",
                    "sudo apt install fonts-dejavu-core" if LINUX else "Install the DejaVu fonts")
    else:
        report.line(OK, "Fonts", "for text on tags")


def check_ports(report: Report) -> None:
    from serial.tools import list_ports
    # ttyS* without a hardware id are Linux's empty legacy ports
    ports = [p for p in list_ports.comports() if p.hwid != "n/a" or "ttyAMA" in p.device]
    if not ports:
        report.line(OPTIONAL, "Serial ports", "none: plug in a hub to use tags")
        return
    report.line(OK, "Serial ports", ", ".join(p.device for p in ports))
    locked = [p.device for p in ports if not WINDOWS and not os.access(p.device, os.R_OK | os.W_OK)]
    if locked:
        fix = "sudo usermod -aG dialout $USER   then log out and in again" if LINUX else ""
        report.line(MISSING, "Port access", f"no permission for {', '.join(locked)}", fix)


# ── building firmware ──────────────────────────────────────────────────────
def check_build(report: Report) -> None:
    report.section("Building firmware (only for the boards you build)")
    build = load(HERE / "build-all.py", "shelfkit_build_all")

    def find(finder, *names: str) -> str | None:
        try:
            return [finder(name) for name in names][0]
        except SystemExit:
            return None

    git = output(["git", "--version"]).strip()
    if git:
        report.line(OK, "Git", git.removeprefix("git version "))
    else:
        report.line(OPTIONAL, "Git", "stamps the commit into the build log",
                    "winget install Git.Git" if WINDOWS else "Install git with your package manager",
                    winget("Git.Git"))

    boards = "Europa, Galileo, Io, Juno, Mariner, Saturn, Hubble"
    sdcc = find(build.find_tool, "sdcc", "sdas8051", "packihx")
    get_sdcc = f"Get {SDCC_TESTED} from https://sourceforge.net/projects/sdcc/files/"
    if sdcc:
        found = re.search(r"\b(\d+\.\d+\.\d+)\b", output([sdcc, "-v"]))
        version = found.group(1) if found else "unknown version"
        if version == SDCC_TESTED:
            report.line(OK, "SDCC", f"{version}  ({boards})")
        else:
            report.line(OK, "SDCC", f"{version}  ({boards})",
                        f"Note: ShelfKit is only tested with {SDCC_TESTED}. {get_sdcc}")
    else:
        report.line(OPTIONAL, "SDCC", boards, get_sdcc)

    gcc = find(build.find_arm, "gcc", "objcopy", "size")
    if gcc:
        version = output([gcc, "-dumpfullversion"]).strip()
        report.line(OK, "Arm GNU Toolchain", f"{version}  (Ganymede, Voyager)")
    else:
        report.line(OPTIONAL, "Arm GNU Toolchain", "Ganymede, Voyager",
                    "winget install Arm.GnuArmEmbeddedToolchain" if WINDOWS
                    else "Install arm-none-eabi-gcc (Debian: sudo apt install gcc-arm-none-eabi)",
                    winget("Arm.GnuArmEmbeddedToolchain"))

    try:
        tools = build.find_pico()
        report.line(OK, "Pico SDK", f"{tools['sdk']}  (Voyager)")
    except SystemExit as problem:
        # find_pico stops at the first thing it misses, so name cmake and ninja here too
        extra = [p for tool, p in (("cmake", "Kitware.CMake"), ("ninja", "Ninja-build.Ninja"))
                 if not shutil.which(tool)]
        fix = str(problem)
        if extra:
            fix += "\n" + ("\n".join(f"winget install {p}" for p in extra) if WINDOWS
                           else "Install cmake and ninja (Debian: sudo apt install cmake ninja-build)")
        report.line(OPTIONAL, "Pico SDK", "Voyager", fix)


# ── flashing boards ────────────────────────────────────────────────────────
def check_flash(report: Report) -> None:
    report.section("Flashing boards over a cable (only for the boards you flash)")
    python = sys.executable
    pack_install = [python, "-m", "pyocd", "pack", "install", GANYMEDE_PART]
    if not installed("pyocd"):
        report.line(OPTIONAL, "pyOCD", "Ganymede, with a Pico running debugprobe",
                    "Run this setup with --install",
                    [[python, "-m", "pip", "install", "pyocd"], pack_install])
    else:
        report.line(OK, "pyOCD", "Ganymede, with a Pico running debugprobe")
        if has_pack(GANYMEDE_PACK):
            report.line(OK, "EFR32FG22 pack", "Ganymede's chip, for pyOCD")
        else:
            report.line(OPTIONAL, "EFR32FG22 pack", "Ganymede's chip, for pyOCD",
                        "Run this setup with --install", [pack_install])

    if not WINDOWS:
        return                              # the two below are Windows programs
    axsdb = None
    if installed("serial"):                 # the server's flasher module imports it
        sys.path.insert(0, str(SERVER))
        from shelfkit import flasher
        axsdb, _ = flasher.resolve_axsdb("")
    if axsdb:
        report.line(OK, "AXSDB", "first flash of Europa and Galileo")
    else:
        report.line(OPTIONAL, "AXSDB", "first flash of Europa and Galileo",
                    "Not in the usual place. Install it from onsemi, or if you have it\n"
                    "elsewhere, set its location in the server's Settings")

    folders = [os.environ.get(name) for name in ("ProgramFiles(x86)", "ProgramFiles")]
    if shutil.which("SmartRFProgConsole") or any(f and (Path(f) / SMARTRF).is_file() for f in folders):
        report.line(OK, "SmartRF Programmer", "Io, Juno, Mariner, with a CC Debugger")
    else:
        report.line(OPTIONAL, "SmartRF Programmer", "Io, Juno, Mariner, with a CC Debugger",
                    "Install TI's SmartRF Flash Programmer (version 1, not 2) from ti.com")


def run_checks() -> Report:
    report = Report()
    check_server(report)
    check_build(report)
    check_flash(report)
    return report


def main() -> int:
    parser = argparse.ArgumentParser(prog="setup", description="Check what ShelfKit needs on this computer.")
    parser.add_argument("--install", action="store_true",
                        help="also install the missing tools that can be installed automatically")
    args = parser.parse_args()
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(errors="replace", line_buffering=True)

    report = run_checks()
    if args.install and report.installs:
        failed = []
        for name, commands in report.installs:
            print(f"\n=== Installing {name} ===")
            for command in commands:
                print("> " + subprocess.list2cmdline(command))
                if subprocess.run(command).returncode != 0:
                    failed.append(name)
                    break
        print("\n=== Checking again ===")
        report = run_checks()
        if failed:
            print(f"\nCould not install: {', '.join(failed)}. See the messages above.")

    print()
    if report.failed:
        print("The server is not ready yet: fix the lines marked MISSING above.")
    else:
        print(f"The server is ready. Start it with {'start.cmd' if WINDOWS else 'sh start.sh'}.")
    if report.absent:
        print("Lines marked -- are optional.", end="")
        if report.installs and not args.install:
            command = "setup.cmd --install" if WINDOWS else "sh setup.sh --install"
            names = ", ".join(name for name, _ in report.installs)
            print(f" {command} installs: {names}.", end="")
        print()
    return 1 if report.failed else 0


if __name__ == "__main__":
    sys.exit(main())
