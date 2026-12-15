# jupiter/io — tag firmware for the SES-imagotag G1 4.4" BWR (CC2510)

> Fleet name: **Io**. Board card and which firmware goes where: [Documentation/fleet/io.md](../../../Documentation/fleet/io.md)

**Status: written, not yet run on a tag.** It builds; the pins in
[`include/board.h`](include/board.h) are still the unverified first guess until
[`../io-probe`](../io-probe/README.md) has run ([hardware notes](../../../Documentation/fleet/io.md)).

What it does:

- **Power-on service screen**: node id, firmware, battery, network, radio channel and a black
  and a red patch, drawn by the tag itself from a display list
  ([`src/svc_layout.h`](src/svc_layout.h), rendered line by line by [`src/svc.c`](src/svc.c);
  preview with `tools/svc_preview.py`). `SHELF_SERVICE_SCREEN 0` turns it off.
- **Check-in cycle** as on the Axsem tags: POLL to the hub ([`../../probes/mariner`](../../probes/mariner/README.md)), listen
  while the answer says data follows, sleep. The first poll after a reset carries the version.
- **Images** stream straight into the display co-processor (4 KB RAM for a 30 KB frame).
  The server must send a G1 frame **400 x 300, RED plane first**, uncompressed (ZCHUNK is
  refused for now); bits as on the Axsem tags (0 = ink), the tag inverts them.
- `SET_ID`, `SET_POLL`, `WIPE` (a reset) are handled; OTA, flash read-back and NFC are not.

- **Sleep**: CC2510 power mode 2 on the 32.768 kHz sleep timer ([`src/pm.c`](src/pm.c)),
  with TI's errata workarounds; ~0.5-1 uA by the datasheet, not measured. The radio is
  configured again after every wake (PM2 loses its calibration registers).
- **Identity**: node id and check-in interval in flash page 31 ([`src/idrec.c`](src/idrec.c));
  random on the first boot, `SET_ID` / `SET_POLL` rewrite it, `WIPE` erases it.

Not yet: OTA, NFC, LEDs (none known on this board), a power estimate in the poll.

The log is a bit-banged 115200 8N1 TX on the debug header's DC pad (P2_2).

## The chip

The **TI CC2510F32**: an 8051 core with a 2.4 GHz transceiver, 32 KB flash and 4 KB RAM
(mapped as XDATA at `0xF000`). Being an 8051, it builds with the same **SDCC** as the
Axsem firmware; its board file is [`boards/ti-cc2510f32.json`](../../boards/ti-cc2510f32.json).

## It needs its own hub

The Axsem tags talk sub-GHz (AX5043); the CC2510 talks **2.4 GHz**. The two cannot hear
each other, so CC2510 tags need a **2.4 GHz hub** (a CC2510/CC2511 board on the server's
serial port, speaking the same ShelfLink frames): that is [`../../probes/mariner`](../../probes/mariner/README.md).

## Build

```
python ShelfKit-Firmware/tooling/build-all.py --targets texas --no-record
```

writes `Release/shelfkit-io-latest.hex` (only the Texas files in `Release/` are
replaced). The image carries the usual `SKFW` version marker ([`src/fwinfo.c`](src/fwinfo.c)).

## What is shared

- `common/shelflink/sl_proto.c`: frame build/parse and the duplicate filter.
- `shelflink.h`, `shelfmsg.h` (message layouts) and `shelfver.h` (version marker).

`shelflink.h` includes `<libmftypes.h>`, which is Axsem's libmf on the other targets;
[`../../platform/cc25xx/shared/compat/libmftypes.h`](../../platform/cc25xx/shared/compat/libmftypes.h) stands in for it here. The radio half comes from
[`../../platform/cc25xx/shared/shelflink`](../../platform/cc25xx/shared/shelflink) (the CC2510 port of the Axsem one) on
[`../../platform/cc25xx/shared/cc_rf`](../../platform/cc25xx/shared/cc_rf).

## Flashing

The CC2510 is programmed over TI's two-wire debug interface (DC/DD + RESET_N) with a
CC Debugger and SmartRF Flash Programmer, or `cc-tool`. There is no ShelfKit bootloader
for it yet, so there is no OTA and no serial update path.

## Next steps

1. Run `g1probe`, copy its pins into `board.h`.
2. Flash the label, check the service screen, a POLL on the hub, and the PM2 current.
3. Server: a 400x300 G1 preset with the red plane first.
