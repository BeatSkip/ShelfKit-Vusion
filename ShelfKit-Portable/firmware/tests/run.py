#!/usr/bin/env python3
"""Builds and runs test_ble.c with the PC's own gcc (or clang).

    python ShelfKit-Portable/firmware/tests/run.py
"""
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
PORTABLE = HERE.parent
FIRMWARE = PORTABLE.parent.parent / "ShelfKit-Firmware"

cc = shutil.which("gcc") or shutil.which("clang")
if not cc:
    sys.exit("no gcc or clang on PATH")
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "test_ble.exe"
    cmd = [cc, "-std=gnu11", "-O1", "-g", "-Wall", "-DSHELF_PORTABLE=1",
           *(f"-I{p}" for p in (PORTABLE / "common/ble", PORTABLE / "ganymede/include",
                                FIRMWARE / "jupiter/ganymede/include",
                                FIRMWARE / "platform/efr32xg22/rail/inc")),
           str(HERE / "test_ble.c"), str(PORTABLE / "ganymede/src/ble_radio.c"),
           str(PORTABLE / "common/ble/ble_ll.c"), str(PORTABLE / "common/ble/ble_gatt.c"), "-o", str(exe)]
    if subprocess.run(cmd).returncode:
        sys.exit(1)
    sys.exit(subprocess.run([str(exe)]).returncode)
