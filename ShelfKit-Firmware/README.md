# ShelfKit-Firmware — one folder per board, named after the fleet

> **Which board needs which firmware?** See [Documentation/fleet/README.md](../Documentation/fleet/README.md).
> Folders follow the fleet names: a planet per manufacturer with a folder per moon (tag model),
> `probes/` for hubs, `telescopes/` for tools. Code shared by every board on one chip lives in
> `platform/<chip>/`.

```
ShelfKit-Firmware/
  jupiter/               SES-imagotag tags
    europa/              Vusion 2.6" BWR, AX8052F143 (8051 + AX5043 sub-GHz), SDCC       board 0x11
    io/                  G1 4.4" BWR, TI CC2510 (8051 + 2.4 GHz), SDCC (skeleton)        board 0x12
    io-probe/            finds the G1 4.4" co-processor pins on a real tag                board 0x12
    ganymede/            V300 7.4" BWRY, EFR32FG22 (Cortex-M33), Arm GCC (skeleton)      board 0x13
  saturn/                SoluM tags
    zbs243/              ZBS243 labels (8051 + 802.15.4), SDCC (skeleton, no moon yet)    board 0x20
  probes/                hubs
    galileo/             AX8052 hub on a Europa board                                    board 0xA1
    juno/                CC2531 USB stick, 802.15.4 (for Ganymede / Saturn)              board 0xA2
    voyager/             RP2350 + CC2500 (2.4 GHz hub) + CC1101 (sub-GHz sniffer), Pico SDK board 0xA3
    mariner/             CC2510 USB-serial adapter, 2.4 GHz (no hardware owned)          board 0xA5
  telescopes/            tools
    hubble/              CH552T + INA219 USB power analyzer, SDCC                        board 0xE1
  platform/              code shared by every board on one chip
    ax8052/              bootloader/ (serial + OTA, at 0xD800), shared/ (axradio, shelfhw,
                         shelflink, shelfota, shelfid), sdk/ and lib/ (the Axsem SDK)
    cc25xx/shared/       cc_hal, cc_rf (CC2510 radio + DMA, CC2531 802.15.4), usb_cdc, cc_gpio,
                         cc_flash, g1epd, shelflink port
  boards/                board definitions (CPU, memory sizes, model), one per chip
  common/                code every board compiles
    shelflink/           the ShelfLink frame format: sl_proto.c, shelflink.h, shelfmsg.h,
                         shelfver.h, shelfboard.h (board IDs)
  tooling/               build-all.py, the flasher, OTA sender, set-id, flash-read
  version.json  build-log.md
```

The `build-all.py` target and the release file carry the same name: `--targets europa` builds
`Release/shelfkit-europa-latest.hex`. The bootloader is `shelfkit-ax8052-bootloader`, the
first-flash bundle `shelfkit-europa-full`.

Every target is a **self-contained project**: its own `src/`, `include/` and `sdcc-project.json`
(or `gcc-project.json` for the Arm one), which names its board by id; the board files live once in
`boards/`. Everything else is reached by relative path, so a new target adds a project without copying
140 MB of vendor code. See [platform/ax8052/README.md](platform/ax8052/README.md) for the Axsem SDK and shared code.

| Folder | Target | What it does |
|---|---|---|
| `jupiter/europa/` | Label | Polls the hub every couple of minutes (adaptive), receives an image (raw or compressed) straight into the panel controller, refreshes, sleeps; takes OTA firmware updates and a wireless id |
| `probes/galileo/` | Hub | Always listening, answers every poll, relays host frames (single and batched) to the tag that just spoke, can draw on its own panel, speaks a line protocol on UART at 115200 |
| `jupiter/io/` | Label (skeleton) | TI **CC2510** tags (8051 + 2.4 GHz radio), SDCC. Builds; no radio or panel driver yet, placeholder pins. Needs a 2.4 GHz hub of its own — see [its README](jupiter/io/README.md) |
| `probes/mariner/` | Hub (CC2510) | The 2.4 GHz hub for CC2510 tags on a CC2510 + USB-serial adapter; same host protocol as `probes/galileo`, so the server drives it unchanged. Built, not yet run on hardware — see [its README](probes/mariner/README.md) |
| `probes/juno/` | Hub (CC2531) | The hub for the EFR32FG22 tags (V300 7.4" BWRY) on a CC2531 USB stick: the same `main.c` and host protocol, with IEEE 802.15.4 frames (channel 25, PAN 0x535A) and the stick's own USB as a CDC serial port. In use with Ganymede — see [its README](probes/juno/README.md) |
| `jupiter/io-probe/` | Pin finder | Finds the SES-imagotag G1 4.4" display co-processor pins (EN/CS/CLK/MOSI/BUSY) and draws them on the panel — see [its README](jupiter/io-probe/README.md) and [fleet/io.md](../Documentation/fleet/io.md) |
| `jupiter/ganymede/` | Label | Silicon Labs **EFR32FG22** tags (Cortex-M33 + 2.4 GHz radio), the 7.4" black/white/red/yellow V300, Arm GCC (`gcc-project.json`, needs `arm-none-eabi-gcc`). Works on hardware: compressed multi-colour pictures, EM2 sleep, wireless updates. Its hub is Juno — see [its README](jupiter/ganymede/README.md) |
| `saturn/zbs243/` | Label (skeleton) | Solum / SoluM labels with the **ZBS243** (8051 + 2.4 GHz 802.15.4 radio, no public datasheet), SDCC. Builds; no clock, radio or panel driver yet, placeholder pins and SoC registers. Needs a 2.4 GHz hub — see [its README](saturn/zbs243/README.md) |
| `probes/voyager/` | Hub (RP2350) | USB to an RP2350 with a CC2500 and a CC1101 on SPI: port 1 is a full 2.4 GHz hub for the CC2510 tags (same host protocol), port 2 a receive-only CC1101 sniffer that tests whether the Axsem fleet can be heard without an AX8052. Pico SDK 2.x; built, not yet run on hardware. See [its README](probes/voyager/README.md) and [probes/README.md](probes/README.md) |
| `telescopes/hubble/` | Power meter (CH552T + INA219) | Standalone USB CDC power analyzer for Axsem tags and other MCUs: microsecond-timestamped CSV streaming, on-chip charge (µAs) & average current integrator, two high-Z digital marker inputs, runtime shunt/PGA/ADC/tare config, and software ROM bootloader entry. SDCC; in use on the bench — see [its README](telescopes/hubble/README.md) |
| `tooling/` | Host scripts | The flasher, `build-all.py` (every target into `Release/`), the OTA sender, `set-id.py` and `flash-read.py` (see [tooling/README.md](tooling/README.md)) |
| `platform/ax8052/bootloader/` | AX8052 serial bootloader | Flash-resident UART bootloader (Axsem V1.1, 38400 baud, at `0xD800`) that erases and programs the application area and jumps to it, and applies an over-the-air image staged in the tag's SPI flash |

jupiter/europa runs on the SES-imagotag Vusion 2.6" BWR label (UU340 variant): AX8052F143 — an 8051 core plus a
sub-GHz radio at 26 MHz — a Good Display **GDEW026Z39** panel (296×152, black/white/red, IL0373),
an NFC chip and a serial flash. `jupiter/europa/` and `probes/galileo/` run on identical hardware; they differ
in their `src/main.c` and their `include/shelf_config.h`; the tag adds the OTA, identity and
compressed-image receivers, the hub keeps a smaller image receiver for its own panel.

## Building

Everything builds with [`tooling/build-all.py`](tooling/build-all.py) from the repo root; the
results land in `Release/` (see [tooling/README.md](tooling/README.md)):

```
python ShelfKit-Firmware/tooling/build-all.py                       # europa, galileo, bootloader
python ShelfKit-Firmware/tooling/build-all.py --targets probes/galileo --no-record   # one target, a test build
python ShelfKit-Firmware/tooling/build-all.py --targets every       # every platform
```

What wires a target to the rest of the tree, from inside a target such as `ShelfKit-Firmware/jupiter/europa/`:

| File | Entries |
|---|---|
| `sdcc-project.json` | `board` (the id, e.g. `axsem-8052f143`), `sources`/`includes` with `../../platform/ax8052/shared/…`, `../../platform/ax8052/sdk/…` and `../../common/shelflink`, `libraries: ["../../platform/ax8052/lib"]`, `defines`, `build.flags`, `build.output_name` |
| `../../boards/*.json` | The board whose `build.mcu` equals that id: CPU, memory model, IRAM/XRAM/code sizes. `axsem-8051.json` = 26 MHz, 256 B IRAM, 8 KB XRAM, 59389 B code, `--model-small` |

If you move a target deeper, its relative paths grow one `../`; the board is found by id, so it
does not care where the target sits.

`sdcc-project.json` is the SDCC-MDF extension's project format, so the extension can still read
it, but the targets no longer carry a `.vscode/` folder for it (2026-11-21): to build one in
VS Code again, give it a `.vscode/settings.json` with `"sdcc.boardsDir": "../../boards"` and
`"sdcc.shellPath": "cmd.exe"`. IntelliSense comes from the repo root's
`.vscode/c_cpp_properties.json`.

## Adding another label type

A new tag model is a new moon: a folder under its planet (for example `jupiter/callisto/`),
named and numbered as in [Documentation/fleet/README.md](../Documentation/fleet/README.md#adding-a-board),
sharing everything that is not board-specific through `platform/<chip>/`. A new chip gets its own
`platform/<chip>/`; only `common/` and `tooling/` are shared across chips. Add the target to
`TARGETS` in `tooling/build-all.py` (the release file is `shelfkit-<target>`).

1. **Copy an existing target**: `jupiter/europa/` for another label, `probes/galileo/` for a second hub.
2. **Rename it** in `sdcc-project.json`: `name`, and `build.output_name` if you want a distinct hex
   (default `firmware`).
3. **Give it an identity** in `include/shelf_config.h`: the fleet-wide `SHELF_NET_ID` and its own
   `SHELF_POLL_INTERVAL_S` (watch the 1 % duty cycle of the 868.3 MHz
   sub-band). The hub must keep `SL_NODE_HUB`; a tag's own node id is generated on first boot and stored in its
   SPI flash (see [tag-identity.md](../Documentation/tag-identity.md)), not set here.
4. **Choose the panel.** `src/epd.c` is the GDEW026Z39 driver: geometry in `epd.h` (`EPD_W`,
   `EPD_H`, `EPD_PLANE_BYTES`), the init sequence and the BUSY handling in `epd.c`. For a different
   panel, add the driver to `platform/ax8052/shared/` — that is where code earns its place once a second
   target needs it — and leave `src/epd.c` as thin wiring. A mono panel has no red plane, so the
   receiving path (`src/img_rx.c`), the wire format (two planes today) and the hub's frame count have
   to agree; the clean way is a capability byte in the poll.
5. **Choose the board**, if the MCU is not an AX8052F143: add a board JSON to `boards/` and
   point `board` in `sdcc-project.json` at its `build.mcu`.
6. **Keep the protocol.** Any tag must speak the same POLL / POLL_RSP / DATA / ACK frames
   ([Documentation/wireless-link.md](../Documentation/wireless-link.md)); the hub and the server only
   know about addresses and frames, not about panel types.
7. **Mind the memory.** `--model-small`, 256 B IRAM, 8 KB XRAM, 59389 B code. SDCC leaves no spare
   internal RAM, so buffers go in `__xdata`; a full 152×296 BWR frame is 2 × 5624 B and cannot be
   held whole — the current design streams it.

## Toolchain and notes

- [SDCC](https://sdcc.sourceforge.net/) 3.6.0, on `PATH` as `sdcc` (or in its default Windows
  install); the Arm target needs `arm-none-eabi-gcc`.
- `build/` is git-ignored and is regenerated; it is safe to delete when paths move under it.
- Each target's README covers that target's drivers, logs and quirks; the Axsem SDK and shared
  code have [platform/ax8052/README.md](platform/ax8052/README.md).
- The layout moved twice. 2026-11-21: `ShelfKit-Axsem` → `axsem/label`, `ShelfKit-Axsem-Hub` →
  `axsem/hub`, `Bootloader` → `axsem/bootloader`, `Shared/` split into `axsem/` and `common/`.
  2026-12-15, to the fleet names: `axsem/label` → `jupiter/europa`, `axsem/hub` → `probes/galileo`,
  `axsem/{bootloader,shared,sdk,lib}` → `platform/ax8052/`, `texas/label` → `jupiter/io`,
  `texas/g1probe` → `jupiter/io-probe`, `texas/hub` → `probes/mariner`, `texas/hub-cc2531` →
  `probes/juno`, `texas/shared` → `platform/cc25xx/shared`, `silabs/label` → `jupiter/ganymede`,
  `solum/label` → `saturn/zbs243`, `hubs/rp2350` → `probes/voyager`, `power-meter` →
  `telescopes/hubble`. The release files were renamed to `shelfkit-<fleet name>` at the same
  time (`shelfkit-axsem` → `shelfkit-europa`, `shelfkit-axsem-hub` → `shelfkit-galileo`,
  `bootloader` → `shelfkit-ax8052-bootloader`, ...); the old build-all target names still work.
