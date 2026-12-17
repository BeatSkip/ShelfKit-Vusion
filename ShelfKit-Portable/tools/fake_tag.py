#!/usr/bin/env python3
"""A pretend Ganymede tag for the Android emulator, to try the app without hardware.

    pip install "bumble[android]" pillow
    python ShelfKit-Portable/tools/fake_tag.py [--out DIR] [--draw SECONDS] [--reject]

Start the emulator first. It offers the service of PROTOCOL.md through the emulator's own
Bluetooth simulation, decodes what the app sends with the server's decoder, and saves it as
DIR/picture-N.png. It says nothing about the firmware: that has its own tests.
"""
import argparse
import asyncio
import struct
import sys
import time
from pathlib import Path

from bumble.core import AdvertisingData, UUID
from bumble.device import Device
from bumble.gatt import Characteristic, CharacteristicValue, Service
from bumble.hci import Address
from bumble.transport import open_transport
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "ShelfKit-Server"))
from shelfkit import eco  # noqa: E402

NODE = 0x6C87
ECO_MAX = 16384
IDLE, RECEIVING, REFRESHING = 0, 1, 2
REJECTED, SHOWN, NONE = 0, 1, 0xFF
PALETTE = [0, 0, 0, 255, 255, 255, 255, 255, 0, 255, 0, 0]


def uuid(n: int) -> UUID:
    return UUID(f"5348454C-464B-4954-8000-{n:012X}")


class Tag:
    def __init__(self, args):
        self.args = args
        self.phase, self.result, self.seconds, self.refused = IDLE, NONE, 0.0, 0
        self.mode = None
        self.count = 0
        self.info = Characteristic(uuid(2), Characteristic.Properties.READ, Characteristic.READABLE,
                                   CharacteristicValue(read=lambda c: self.read_info()))
        self.message = Characteristic(
            uuid(3), Characteristic.Properties.WRITE | Characteristic.Properties.WRITE_WITHOUT_RESPONSE,
            Characteristic.WRITEABLE, CharacteristicValue(write=lambda c, v: self.on_message(bytes(v))))
        self.status = Characteristic(
            uuid(4), Characteristic.Properties.READ | Characteristic.Properties.NOTIFY, Characteristic.READABLE,
            CharacteristicValue(read=lambda c: self.read_status()))

    def read_info(self) -> bytes:
        return struct.pack("<BBHBBBHHHBHbHB", 1, 0x13, NODE, 1, 1, 1, 72, 800, 480, 4, 3010, 21, ECO_MAX, 0)

    def read_status(self) -> bytes:
        return struct.pack("<BBHB3x", self.phase, self.result, int(self.seconds * 10), self.refused)

    def notify(self):
        asyncio.ensure_future(self.device.notify_subscribers(self.status, self.read_status()))

    def reject(self, why: str):
        print("rejected:", why)
        self.mode, self.phase, self.result = None, IDLE, REJECTED
        self.notify()

    def on_message(self, m: bytes):
        op = m[0]
        if op == 1:
            self.phase, self.result, self.mode = RECEIVING, NONE, "begun"
            self.packed, self.planes, self.started = b"", [b"", b""], time.monotonic()
        elif op not in (2, 3, 11, 12):
            self.refused += 1
            self.notify()
        elif self.mode is None:
            return
        elif op in (2, 11):
            offset = m[2] | m[3] << 8
            have = self.packed if op == 11 else self.planes[m[1]]
            if offset != len(have) or (op == 11 and offset + len(m) - 4 > ECO_MAX):
                return self.reject(f"chunk at {offset}, expected {len(have)}")
            if op == 11:
                self.packed += m[4:]
            else:
                self.planes[m[1]] += m[4:]
        elif op == 12:
            if self.args.reject or (m[2] | m[3] << 8) != len(self.packed):
                return self.reject("wrong length")
        elif op == 3:
            asyncio.ensure_future(self.draw())

    async def draw(self):
        took = time.monotonic() - self.started
        raw = b"".join(self.planes)
        frame = eco.decode_bwry(self.packed) if self.packed else raw
        if len(frame) != 96000:
            return self.reject(f"{len(frame)} bytes of picture")
        self.phase = REFRESHING
        self.notify()
        codes = bytes(b >> s & 3 for b in frame for s in (6, 4, 2, 0))
        native = Image.frombytes("P", (480, 800), codes)
        native.putpalette(PALETTE)
        self.count += 1
        path = Path(self.args.out) / f"picture-{self.count}.png"
        native.rotate(90, expand=True).save(path)
        print(f"{path}: {len(self.packed) or len(raw)} bytes, "
              f"{'compressed' if self.packed else 'raw'}, received in {took:.1f} s", flush=True)
        await asyncio.sleep(self.args.draw)
        self.mode, self.phase, self.result, self.seconds = None, IDLE, SHOWN, self.args.draw
        self.notify()


async def main(args):
    tag = Tag(args)
    async with await open_transport(args.transport) as link:
        device = Device.with_hci(f"Ganymede-{NODE:04X}", Address("C0:13:00:00:6C:87"), link.source, link.sink)
        tag.device = device
        device.add_service(Service(uuid(1), [tag.info, tag.message, tag.status]))
        await device.power_on()
        advert = AdvertisingData([
            (AdvertisingData.FLAGS, b"\x06"),
            (AdvertisingData.COMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS, bytes(uuid(1))),
            (AdvertisingData.MANUFACTURER_SPECIFIC_DATA, struct.pack("<H2sBH", 0xFFFF, b"SK", 0x13, NODE)),
        ])
        name = AdvertisingData([(AdvertisingData.COMPLETE_LOCAL_NAME, device.name.encode())])
        await device.start_advertising(auto_restart=True, advertising_data=bytes(advert),
                                       scan_response_data=bytes(name))
        print(f"{device.name} is advertising", flush=True)
        await link.source.wait_for_termination()


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", default=".")
    ap.add_argument("--draw", type=float, default=5.0, help="how long drawing takes (a real tag: 22)")
    ap.add_argument("--reject", action="store_true", help="refuse compressed pictures, to see the app's error")
    ap.add_argument("--transport", default="android-netsim", help="a Bumble transport")
    asyncio.run(main(ap.parse_args()))
