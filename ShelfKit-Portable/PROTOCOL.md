# Bluetooth protocol, version 1

Bluetooth LE, 1M PHY. The tag is a connectable peripheral with a static random address. One phone
at a time. No pairing or encryption.

## Advertising

Every second (`PORTABLE_ADV_MS`) on channels 37, 38 and 39, except while the tag talks to its hub
or redraws.

| Where | Contents |
|---|---|
| Advertisement | Flags; the 128-bit service UUID; manufacturer data `FF FF 'S' 'K' board node_lo node_hi` |
| Scan response | Name, `Ganymede-XXXX` (XXXX = node ID) |

`0xFFFF` is Bluetooth's company ID for tests; a product would need its own.

## Service

UUIDs are `5348454C-464B-4954-8000-0000000000xx` ("SHELFKIT" in ASCII). Numbers are little endian.

| xx | Name | Use | |
|---|---|---|---|
| `01` | Service | | |
| `02` | INFO | read | What the tag is, 20 bytes |
| `03` | MESSAGE | write, write without response | One ShelfLink message, at most MTU − 3 (244) bytes |
| `04` | STATUS | read, notify | What happened to the picture, 8 bytes |

**INFO**

| Byte | |
|---|---|
| 0 | Protocol version, 1 |
| 1 | Board ID (`0x13` Ganymede) |
| 2–3 | Node ID |
| 4–6 | Firmware major, minor, patch |
| 7–8 | Build number |
| 9–10, 11–12 | Width, height of the upright picture (800, 480) |
| 13 | Number of colours (4) |
| 14–15 | Battery, mV |
| 16 | Temperature, °C, signed |
| 17–18 | Largest compressed picture, bytes (16384) |
| 19 | 0 |

**STATUS**

| Byte | |
|---|---|
| 0 | 0 idle, 1 receiving, 2 redrawing |
| 1 | Last picture: `FF` none yet, 0 rejected, 1 shown, 2 the panel did not finish |
| 2–3 | How long the redraw took, 0.1 s |
| 4 | Messages refused because Bluetooth may not send them |
| 5–7 | 0 |

## Sending a picture

Messages use the opcodes of `shelfmsg.h`. Subscribe to STATUS first.

1. `01`: begin. Resets the result to `FF`.
2. The data, in order and without gaps, either compressed or raw:
   - Compressed: `0B 00 off_lo off_hi data…`, repeated, then `0C 00 len_lo len_hi`.
   - Raw: `02 half off_lo off_hi data…`. Half 0 is the first 48,000 bytes, half 1 the rest; offsets
     start at 0 in each.
3. `03`: end. The tag notifies *redrawing*, redraws for about 22 s, then notifies *idle* with the result.

*Idle* with result 0 before step 3 means a chunk was wrong: start again. The connection stays up
while the tag redraws. The tag ends it after 60 s without a message.

**Picture format.** Turn the upright 800×480 picture 90° clockwise, so its left edge becomes row 0
of the 480×800 scan. Two bits a pixel, first pixel in the top bits: 0 black, 1 white, 2 yellow,
3 red. Compressed pictures are one ECO file with the colours black, red, yellow
(`compress_bwry` in `ShelfKit-Server/shelfkit/eco.py` defines it). If it is larger than INFO
allows, send the picture raw.

Every other opcode (firmware, ID, poll settings, erase, flash, NFC) is ignored and counted in
STATUS byte 4.
