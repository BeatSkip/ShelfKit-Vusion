#!/usr/bin/env python3
"""Read the G1 pin finder's result log out of a CC2510 with the CC Debugger.

jupiter/io-probe writes 8-byte records into flash pages 30-31 (0x7800) as it works; this reads
the flash with SmartRF Flash Programmer's console and decodes them.

    python ShelfKit-Firmware/tooling/io-probe-read.py            # read the chip, decode
    python ShelfKit-Firmware/tooling/io-probe-read.py dump.hex   # decode a saved read-back

Reading halts the chip: power-cycle the tag (debugger cable off) to run it again.
"""

import subprocess
import sys
import tempfile
from pathlib import Path

PROG = Path(r"C:\Program Files (x86)\Texas Instruments\SmartRF Tools\Flash Programmer\bin\SmartRFProgConsole.exe")
PAGE = 0x7800              # pages 30-31
ERR = {0: "ANSWERED", 1: "BUSY stuck high", 2: "BUSY never rose", 3: "state error"}


def pin(p):
    return "none" if p == 0xFF else f"P{p >> 4}_{p & 7}"


def pins(r):
    en = pin(r[1]) + ("" if r[2] == 0xFF else "+" + pin(r[2]))
    return (f"EN={en}({'H' if r[7] else 'L'}) CS={pin(r[3])} CLK={pin(r[4])} "
            f"MOSI={pin(r[5])} BUSY={pin(r[6])}")


def read_hex(path):
    data, base = {}, 0
    for line in Path(path).read_text().splitlines():
        if not line.startswith(":"):
            continue
        n, a, t = int(line[1:3], 16), int(line[3:7], 16), int(line[7:9], 16)
        if t == 4:
            base = int(line[9:13], 16) << 16
        elif t == 0:
            for i in range(n):
                data[base + a + i] = int(line[9 + 2 * i:11 + 2 * i], 16)
    return bytes(data.get(PAGE + i, 0xFF) for i in range(2048))


def decode(page):
    if page[:5] != bytes([0xA0]) + b"G1PF":
        print("no pin finder log in pages 30-31 (not run yet, or another firmware wrote it)")
        print("first bytes:", page[:16].hex(" "))
        return
    for off in range(0, 2048, 8):
        r = page[off:off + 8]
        t = r[0]
        if t == 0xFF:
            print(f"-- end of log ({off // 8} records)")
            return
        if t == 0xA0:
            print("start")
        elif t & 0xF0 == 0x10:
            print(f"try {pins(r)} -> {ERR.get(t & 0x0F, t & 0x0F)}")
        elif t == 0x20:
            print(f"  frame drawn: err={r[1]} refresh={r[2] | r[3] << 8} ms")
        elif t == 0x30:
            c = [f"{pin(r[2 + 2 * i])}{'H' if r[3 + 2 * i] else 'L'}" for i in range(min(r[1], 3))]
            print(f"EN search: {r[1]} candidates {' '.join(c)}")
        elif t == 0x40:
            print(f"brute force EN#{r[1]} {pin(r[3])}{'H' if r[4] else 'L'} wake {r[2] * 5} ms, "
                  f"{r[5]} output candidates")
        elif t == 0x41:
            print(f"  CS {pin(r[1])} done")
        elif t == 0x50:
            print(f"*** FOUND {pins(r)}")
        elif t == 0x5F:
            print("*** nothing found")
        else:
            print("?", r.hex(" "))


def main():
    if len(sys.argv) > 1:
        decode(read_hex(sys.argv[1]))
        return
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / "readback.hex"
        res = subprocess.run([str(PROG), "S", "R", f"F={out}"], capture_output=True, text=True)
        if not out.exists():
            print(res.stdout, res.stderr)
            raise SystemExit("read failed")
        decode(read_hex(out))


if __name__ == "__main__":
    main()
