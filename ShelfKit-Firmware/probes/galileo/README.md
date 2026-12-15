# probes/galileo — the hub target

> Fleet name: **Galileo**. Board card and which firmware goes where: [Documentation/fleet/galileo.md](../../../Documentation/fleet/galileo.md)

The hub half of ShelfKit: it listens permanently, **answers every tag poll** (the answer *is* the
acknowledgement), and **forwards images from the host to the tag that just spoke**. Everything the
host knows about the fleet arrives on this board's UART.

Same board as [`../jupiter/europa`](../../jupiter/europa) — SES-imagotag Vusion 2.6", AX8052F143 + GDEW026Z39 — but
wired to a PC by serial cable instead of running on a shelf. It keeps the e-paper driver so the hub
can show something itself later; it can also show an image the host sends over serial (below).

## What it does

```
radio: always in receive
  POLL  from a tag ──► POLL_RSP (carries the hub's RSSI) ──► tag treats it as the ACK
      and logs: POLL src=<addr> seq=… rssi=… up=…s att=… hubrssi=…
  DATA  from the host (over UART) ──► reliable DATA frames to that address, one chunk at a time
      and logs: SENT <addr> ok|fail att=N
```

- **`src/main.c`** — the radio loop plus the **host command channel** on UART0 (115200 8N1), one hex
  line per command: `P` → `PONG`; `V` → re-print the boot banner; `S<addr:4><payload><chk:2>` → send one reliable frame and answer
  `SENT <addr> ok|fail att=N`; `B…` → the same for up to 16 frames in one line (the hub sends them back
  to back); `N…` → windowed `SL_T_WDATA` send (up to 1100 B / 8 frames of 128 B, one ACK at the end, `SENT <addr> ok|fail att=N win=K`); `M…` → multicast `SL_T_WDATA` broadcast to a group address; `Q<id>` / `U<id>` → **pre-arm** / un-arm a tag; `W<id><hh>` → one-shot per-tag delay of `hh*10` s; `L<hh>` → ask every tag to wait `hh*10` s; `F<nn>` → switch radio profile (`0..6`, `OK radio <n>`, see [Documentation/radio-profiles.md](../../../Documentation/radio-profiles.md)); `G0`/`G1` → green activity flashes off/on (`OK led 0|1`, back on after a reset; the banner says `led=1|0`); `D…` → draw on the hub's own panel (below). The
  reply goes out before anything is logged, because the tag only waits `SL_RSP_TIMEOUT_MS`. The boot
  banner (`*** ShelfKit hub, node 0001 net 5a dump=1 batch=1 show=0 unarm=1 wait=1 bgshow=0 win=1 mc=1 radio=0 led=1`) advertises what this build can do:
  `dump` relays flash read-backs and multicast `miss=` bitmaps, `batch` accepts `B`, `show`/`bgshow` accept `D`, `unarm`/`wait` accept `U`/`W`, `win`/`mc` accept `N`/`M` 128-byte windows and multicast, `radio` reports the active profile (`F`), and `fastbaud=460800` advertises the auto-negotiated 4× UART mode (`H4` / `H1`, backed by a high-priority `INT_UART0` RX ISR and a 3 s auto-revert if unconfirmed).
- **`src/img_rx.c`** — the hub's copy of the image receiver, fed by `D` lines instead of the radio.
- **`src/epd.c`**, **`src/spi.c`**, **`src/flash.c`**, **`src/pwr.c`**, **`src/board.c`** — the panel
  driver and hardware helpers, shared in spirit with the tag (same hardware pin map).
- The `POLL src=…` line is the whole fleet view: the server parses it, and every tag that ever
  announced itself appears in the Fleet table.

The protocol, the frame format, the retry rules and the exact log lines are in
[Documentation/wireless-link.md](../../../Documentation/wireless-link.md).

## Configuration — `include/shelf_config.h`

| Setting | Meaning |
|---|---|
| `SHELF_NODE_ID` | Must stay `SL_NODE_HUB` (`0x0001`) — tags address the hub, not a node id |
| `SHELF_NET_ID` | Network id, must match every tag in the fleet (`0x5A`) |
| `SHELF_POWER_LINES` | Hold the panel supply (U4, PA5) on from boot. Not a radio setting; leave off. PA2 (U5) is always parked low |
| `HUB_DISPLAY` | The hub's own panel (0 since 1.1.0-62). With 0 the `D` command answers `ERR cmd`, the banner says `show=0 bgshow=0` and the server's hub display leaves the hub alone. Build with `--define HUB_DISPLAY=1` once the PB5-RST trace is cut (see below) |

## Building and flashing

From the repo root, `python ShelfKit-Firmware/tooling/build-all.py --targets galileo`; the
hex lands in `Release/`. Over the serial port, flash the app-only image:

```
python ShelfKit-Firmware/tooling/axsem-flasher.py Release/shelfkit-galileo-latest.hex -p COM7
```

On a Raspberry Pi with RESET and BOOT wired to GPIO pins instead of RTS/DTR (BCM numbers, see
[the server README](../../../ShelfKit-Server/README.md#reset-and-boot-on-raspberry-pi-gpio-pins)):

```
python ShelfKit-Firmware/tooling/axsem-flasher.py Release/shelfkit-galileo-latest.hex -p /dev/serial0 --gpio-reset 17 --gpio-boot 27
```

By hand, from this folder:

```powershell
$flags = @('-mmcs51','--model-small','--iram-size','256','--xram-size','8192','--code-size','59389')
& 'C:\Program Files\SDCC\bin\sdcc.exe' @flags '-Iinclude' '-I../platform/ax8052/sdk/libmf/include' '-I../platform/ax8052/shared/axradio/inc' '-I../platform/ax8052/shared/shelfhw/inc' '-I../common/shelflink/inc' 'src/main.c' -c -o build/main.rel
# … the rest of src/*.c, then link with ../platform/ax8052/lib/*.lib
```

The current release build (1.1.0-64, `HUB_DISPLAY 0`) is about 26.6 KB of code and 7.0 KB of XRAM (most of it the 2 KB host receive ring and the 1,100-byte batch/window buffers) out of the 59,389 B / 8,192 B the memory model allows; internal RAM has roughly 149 B of stack left.

## Talking to it from the host

The server does this for you ([`../../ShelfKit-Server`](../../../ShelfKit-Server)); by hand:

```
python ../../ShelfKit-Server/shelfkit/hubhost.py COM4 ping              # expect PONG
python ../../ShelfKit-Server/shelfkit/hubhost.py COM4 send 0100 pic.png # push one image
python ../../ShelfKit-Server/shelfkit/hubhost.py COM4 serve images/     # push new images as tags announce
```

## Notes that cost real time

- **DTR/RTS are not what the docs say on every adapter.** On this board a *released* DTR at reset
  starts the application and an *asserted* one starts the AX8052 serial bootloader — the flasher
  asserts DTR to flash, which is why it works while the reset recipe in the vendor notes fails. The
  server learns the polarity instead of assuming it (`Reset` in the Hub screen's port pane).
- **An RTS glitch is a reset pulse.** Opening a serial port re-applies the modem lines, so the server
  opens the port once and pushes images over it, rather than reopening per transfer.
- UART0 RX is PB5, which is also the panel reset line — the hub's panel is not touched while the
  command channel is in use, and the pin conflict is the reason.
- A full raw image is 404 DATA frames of 28 payload bytes (a compressed label is ~30); the transfer is
  reliable per frame, so a slow link shows up as `att=N` on individual frames, not as a corrupted panel.

## Showing an image on the hub's own panel

**Off by default (`HUB_DISPLAY 0`).** On an unmodified board the image never lands: it arrives
over serial on PB5, which is also the panel's RST, so every byte resets the panel. The same
board shows images fine as a tag, because there the image comes over the radio. Cut the trace
and pull RST up (next paragraphs), then build with `HUB_DISPLAY=1`.

`D<msg><chk:2>` carries the same `SM_OP_IMG_BEGIN/CHUNK/END` messages a tag receives over
the air, and feeds them to the tag's `img_rx.c` (copied here with `epd.c`). The hub answers
`OK img` per message; `END` answers only after the refresh (~15 s), during which the hub
keeps its radio but the host must not send. Chunks can be up to 128 bytes. The banner
advertises it as `show=1`.

```
python ../../ShelfKit-Server/shelfkit/hubhost.py COM4 show pic.png
python ../../ShelfKit-Server/shelfkit/hubhost.py COM4 stats       # CPU/RAM/disk of this PC
```

**PB5 is both the panel's RST and the serial RX.** With `HUB_EPD_RST_PULSE 0` (default,
`include/shelf_config.h`) the hub never drives PB5, but while the trace is connected every byte
the host sends is still a reset pulse on the panel. If the picture is garbled or stops half way,
cut the trace between PB5 and the panel's RST pin.

The panel is then **reset over SPI** (`HUB_EPD_SOFT_RESET 1`, the default): `epd_open()` clears
and sets `RST_N`, bit 0 of the IL0373's panel setting register (`PSR`, `0x00`), which resets the
controller like the pin does. Only the RST pin can wake the IL0373 from deep sleep, so the hub
never sends deep sleep (`0x07`); it ends a refresh with power off (`0x02`) and switches the panel
rail off. The panel's RST input has to sit high after the cut (pulled up, not floating): a
floating RST that drifts low holds the controller in reset, and no SPI command gets past that.
`HUB_EPD_SOFT_RESET 0` brings back the older reset by switching the panel rail off for 250 ms.

## The serial link is the fragile part

Host commands arrive on UART0 RX (PB5) and the radio log goes out on UART0 TX (PB4), at
115200 baud. The AX8052's UART has a **one byte** receive buffer, and the hub prints a
`SENT` line for every frame of an image push - so a command that arrived while a line
was printing lost bytes and came back as `ERR chk` / `ERR len`. That is what stalled a
push when another tag polled at the same moment.

`log_putc()` now collects receive bytes while it waits for the transmitter, into a 64
byte ring that `host_rx_getc()` drains first. Keep that in mind when adding logging: the
more the hub says per frame, the less headroom there is for the host's next command.
