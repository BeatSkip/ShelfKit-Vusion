---
name: shelfkit-fleet
description: The map of every ShelfKit board, by its fleet name (planets = manufacturers, moons = tag models, probes = hubs, telescopes = tools): Europa, Io, Ganymede, Saturn, Galileo, Juno, Voyager, Hubble. Says which firmware folder, build-all target, release file, programmer and hub belongs to each board, and which radio links must stay in step. Load it whenever a task names a board, tag, hub, chip or brand (Vusion, G1, V300, SES-imagotag, Solum, AX8052, CC2510, CC2531, EFR32, ZBS243, RP2350, CC2500, CC1101, CH552), before building or flashing anything, and before adding a new board.
---

# ShelfKit fleet

The reference is [Documentation/fleet/README.md](../../../Documentation/fleet/README.md):
the naming scheme, the tag and hub tables, which hub talks to which tag, and how to add a
board. Every board has a page `Documentation/fleet/<name>.md` whose card (the table at the top)
always has the same fields: Name, Kind, Model, MCU, Radio, Panel, Power, Firmware,
Release file, Flash with, Talks to, Status, Units, Skill / deep docs. Read the card first.

## Quick lookup

| Name | What | Firmware folder (`ShelfKit-Firmware/`) | build-all | Release file | Hub / served |
|---|---|---|---|---|---|
| Europa | SES-imagotag Vusion 2.6" BWR, AX8052F143 | `axsem/label` + `axsem/bootloader` | `europa` (= `axsem`), `bootloader` | `shelfkit-axsem-*.hex`, `-full-` for a blank board | Galileo |
| Io | SES-imagotag G1 4.4" BWR, CC2510 + LPC1114 | `texas/label`, pin finder `texas/g1probe` | `io` (= `texas`), `g1probe` | `shelfkit-texas-*.hex` | Voyager |
| Ganymede | SES-imagotag V300 7.4" BWRY, EFR32FG22 | `silabs/label` | `ganymede` (= `silabs`) | `shelfkit-silabs-*.hex` | Juno |
| Saturn | SoluM ZBS243 labels (no moon yet) | `solum/label` | `saturn` (= `solum`) | `shelfkit-solum-*.hex` | Juno |
| Galileo | AX8052 hub (a Europa board), COM4 | `axsem/hub` | `galileo` (= `axsem-hub`) | `shelfkit-axsem-hub-*.hex` | Europa |
| Juno | CC2531 USB stick hub, 802.15.4 | `texas/hub-cc2531` | `juno` (= `texas-hub-cc2531`) | `shelfkit-texas-hub-cc2531-*.hex` | Ganymede, Saturn |
| Voyager | RP2350 + CC2500 + CC1101 hub | `hubs/rp2350` | `voyager` (= `rp2350-hub`) | `shelfkit-rp2350-hub-*.uf2` | Io; listens to Europa |
| Hubble | CH552T + INA219 power meter | `power-meter` | `hubble` (= `power-meter`) | `shelfkit-power-meter-*.hex` | (tool) |

Build: `python ShelfKit-Firmware/tooling/build-all.py --targets <name> [--no-record]`.
Status, units and flashing commands are on each page; they change, so read them there
rather than trusting this table.

## Rules

- **One moon = one firmware target.** A tag with a different MCU or radio is a new moon, even
  at the same brand and size. A new PCB revision with the same firmware is `<Moon>-B`.
  Single tags are `<Moon>-<node id>` (Europa-3DEA).
- **The fleet names are aliases.** Release file names, folder names and the build-all
  targets stay as they are: the server (`ShelfKit-Server/shelfkit/flasher.py`
  `OTHER_FAMILIES`) and the tools match on them. A new non-Axsem release family must be added
  to `OTHER_FAMILIES`, or the server will offer it for flashing onto an Axsem tag.
- **Linked radios change together.** A hub and its tags must keep the same PHY:
  - Europa ↔ Galileo: `axsem/shared/axradio/config.c` (and Voyager's CC1101 decoder in
    `hubs/rp2350/src/sniff.c`, which assumes HDLC, LSB first, sync CC AA CC AA, CRC-16);
  - Io ↔ Voyager: `texas/shared/cc_rf/cc_rf.c` and `hubs/rp2350/src/cc2500.c`;
  - Ganymede/Saturn ↔ Juno: 802.15.4 ch 25, PAN 0x535A (`texas/shared/cc_rf/inc/cc_rf.h`).
- **Every hub speaks the same host protocol** (`P V Q L G S B`, from `axsem/hub/src/main.c`)
  and lists its extras in the banner. Keep the log line formats byte for byte: the server
  parses them.
- Never flash a `-full-` image through a serial bootloader. Io and Ganymede first flashes
  erase the stock firmware for good.

## Other skills

- Europa, Galileo, `axsem/*`: load `axsem-expert` before touching the code.
- Server apps and layouts: `shelfkit-apps`.

## Keeping it current

When a board's status, units, pins or firmware change, update its page's card and the row
in `Documentation/fleet/README.md`. When a board is added, follow "Adding a board" there,
and add its row to the quick lookup above.
