---
name: shelfkit-fleet
description: The map of every ShelfKit board, by its fleet name (planets = manufacturers, moons = tag models, probes = hubs, telescopes = tools): Europa, Io, Ganymede, Saturn, Galileo, Juno, Voyager, Mariner, Hubble, and their one-byte board IDs (shelfboard.h). Says which firmware folder, build-all target, release file, programmer and hub belongs to each board, and which radio links must stay in step. Load it whenever a task names a board, tag, hub, chip or brand (Vusion, G1, V300, SES-imagotag, Solum, AX8052, CC2510, CC2531, EFR32, ZBS243, RP2350, CC2500, CC1101, CH552), before building or flashing anything, and before adding a new board.
---

# ShelfKit fleet

The reference is [Documentation/fleet/README.md](../../../Documentation/fleet/README.md):
the naming scheme, the tag and hub tables, which hub talks to which tag, and how to add a
board. Every board has a page `Documentation/fleet/<name>.md` whose card (the table at the top)
always has the same fields: Name, Board ID, Kind, Model, MCU, Radio, Panel, Power, Firmware,
Release file, Flash with, Talks to, Status, Units, Skill / deep docs. Read the card first.

## Quick lookup

| Name | ID | What | Firmware folder (`ShelfKit-Firmware/`) | build-all | Release file | Hub / served |
|---|---|---|---|---|---|---|
| Europa | 0x11 | SES-imagotag Vusion 2.6" BWR, AX8052F143 | `jupiter/europa` + `platform/ax8052/bootloader` | `europa`, `bootloader` | `shelfkit-europa-*.hex`, `-full-` for a blank board | Galileo |
| Io | 0x12 | SES-imagotag G1 4.4" BWR, CC2510 + LPC1114 | `jupiter/io`, pin finder `jupiter/io-probe` | `io`, `io-probe` | `shelfkit-io-*.hex` | Voyager |
| Ganymede | 0x13 | SES-imagotag V300 7.4" BWRY, EFR32FG22 | `jupiter/ganymede` | `ganymede` | `shelfkit-ganymede-*.hex` | Juno |
| Saturn | 0x20 | SoluM ZBS243 labels (no moon yet) | `saturn/zbs243` | `saturn` | `shelfkit-saturn-*.hex` | Juno |
| Galileo | 0xA1 | AX8052 hub (a Europa board), COM4 | `probes/galileo` | `galileo` | `shelfkit-galileo-*.hex` | Europa |
| Juno | 0xA2 | CC2531 USB stick hub, 802.15.4 | `probes/juno` | `juno` | `shelfkit-juno-*.hex` | Ganymede, Saturn |
| Voyager | 0xA3 | RP2350 + CC2500 + CC1101 hub | `probes/voyager` | `voyager` | `shelfkit-voyager-*.uf2` | Io; listens to Europa |
| Mariner | 0xA5 | CC2510 USB adapter hub (no hardware owned) | `probes/mariner` | `mariner` | `shelfkit-mariner-*.hex` | Io |
| Hubble | 0xE1 | CH552T + INA219 power meter | `telescopes/hubble` | `hubble` (= `telescopes/hubble`) | `shelfkit-hubble-*.hex` | (tool) |

Build: `python ShelfKit-Firmware/tooling/build-all.py --targets <name> [--no-record]`.
Status, units and flashing commands are on each page; they change, so read them there
rather than trusting this table.

## Rules

- **One moon = one firmware target.** A tag with a different MCU or radio is a new moon, even
  at the same brand and size. A new PCB revision with the same firmware is `<Moon>-B`.
  Single tags are `<Moon>-<node id>` (Europa-3DEA).
- **Everything carries the fleet name.** Folder `ShelfKit-Firmware/<planet>/<moon>` (hubs
  `probes/<name>`, tools `telescopes/<name>`), build-all target `<name>`, release file
  `shelfkit-<name>-*`. Chip-wide code is in `platform/ax8052` and `platform/cc25xx`; the AX8052
  bootloader is `shelfkit-ax8052-bootloader`, the Europa first-flash bundle `shelfkit-europa-full`.
  Old target names (`axsem`, `texas`, ...) still build. A new non-AX8052 release must be added to
  `OTHER_FAMILIES` in `ShelfKit-Server/shelfkit/flasher.py`, or the server offers it for flashing
  onto an AX8052 board (images with a foreign board ID are refused there anyway).
- **Board IDs** live in `ShelfKit-Firmware/common/shelflink/inc/shelfboard.h` (copy in
  `ShelfKit-Server/shelfkit/firmware.py` `BOARDS`). Every project sets
  `SHELF_BOARD_ID=SHELF_BOARD_<NAME>` and has `SHELF_BOARD_INFO_DEFINE;` in one source file, so
  each image carries `S K B D id ~id`. Tags send the ID in poll byte 23 (`board=hh` on the hub's
  POLL line). Until a tag has reported its ID the server goes by the radio of the hub that hears it
  (`HUB_RADIO_TAG_BOARD` in `app.py`); panel sizes per ID are in `displays.py`. The server refuses an OTA image whose ID differs from the tag's, and a Europa tag
  from 1.1.0-69 refuses one without its own ID. Never reuse or renumber an ID.
- **Linked radios change together.** A hub and its tags must keep the same PHY:
  - Europa ↔ Galileo: `platform/ax8052/shared/axradio/config.c` (and Voyager's CC1101 decoder in
    `probes/voyager/src/sniff.c`, which assumes HDLC, LSB first, sync CC AA CC AA, CRC-16);
  - Io ↔ Voyager: `platform/cc25xx/shared/cc_rf/cc_rf.c` and `probes/voyager/src/cc2500.c`;
  - Ganymede/Saturn ↔ Juno: 802.15.4 ch 25, PAN 0x535A (`platform/cc25xx/shared/cc_rf/inc/cc_rf.h`).
- **Every hub speaks the same host protocol** (`P V Q L G S B`, from `probes/galileo/src/main.c`)
  and lists its extras in the banner. Keep the log line formats byte for byte: the server
  parses them.
- Never flash a `-full-` image through a serial bootloader. Io and Ganymede first flashes
  erase the stock firmware for good.

## Other skills

- Europa, Galileo, `platform/ax8052`: load `axsem-expert` before touching the code.
- Server apps and layouts: `shelfkit-apps`.

## Keeping it current

When a board's status, units, pins or firmware change, update its page's card and the row
in `Documentation/fleet/README.md`. When a board is added, follow "Adding a board" there,
and add its row to the quick lookup above.
