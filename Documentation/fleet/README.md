# Fleet: every board, its name and its firmware

This is the one place that says **which board needs which firmware, which hub it talks to,
and how to flash it**. Every board has its own page in this folder with the same layout
([_template.md](_template.md)). Pages hold the hardware facts; the code's own README holds
the code details. The two link to each other.

## The naming scheme

| Level | Named after | Rule |
|---|---|---|
| Manufacturer | a **planet** | One planet per brand. |
| Tag model | a **moon** of that planet | **One moon = one firmware target.** A different MCU or radio always gets a new moon, even at the same brand and size. Within a planet, a bigger moon means a bigger screen. |
| PCB revision | moon + letter | `Europa-B` when the board changes but the firmware stays the same. |
| Single tag | moon + node id | `Europa-3DEA`: the node id the tag reports (see [tag-identity.md](../tag-identity.md)). |
| Hub | a **space probe** | Probes visit planets; a hub serves one or more moons. Several units of one hub get a number: `Juno-1`, `Juno-2`. |
| Tool (non-radio board) | a **telescope** | Telescopes observe things, so measuring tools get telescope names. |

Planets with no tags yet are reserved, so new brands land in a predictable place:
**Uranus** = Hanshow (Miranda, Ariel, Umbriel, Titania, Oberon), **Neptune** = Pricer
(Proteus, Triton), **Mars** = our own boards (Phobos, Deimos). Free probe names: **Pioneer**
(planned for an ESP32-S3 Wi-Fi hub), Cassini, New Horizons.

## Tags

| Name | Tag | MCU / radio | Air interface | Firmware (`build-all` target) | Release file | Flashed with | Hub | Status |
|---|---|---|---|---|---|---|---|---|
| [**Europa**](europa.md) (Jupiter) | SES-imagotag Vusion 2.6" BWR (UU340) | AX8052F143 (8051 + AX5043) | 868 MHz FSK, ShelfLink | `axsem/label` (`axsem`, alias `europa`) + `axsem/bootloader` | `shelfkit-axsem-full-*.hex` (first flash), `shelfkit-axsem-*.hex` (OTA) | AXSDB debugger (blank board), serial bootloader, OTA | Galileo | **In service:** Europa-3DEA, -E1D6, -5F6C, -55FD |
| [**Io**](io.md) (Jupiter) | SES-imagotag G1 4.4" BWR (RFRTx006H) | CC2510F32 + LPC1114 display co-processor | 2.4 GHz 250 kBaud MSK, ch 125 | `texas/label` (`texas`, alias `io`); pin finder `texas/g1probe` (`g1probe`) | `shelfkit-texas-*.hex`, `shelfkit-g1probe-*.hex` | CC Debugger + SmartRF Flash Programmer | Voyager (CC2500) | One unit erased, running g1probe; pins unverified; label not yet run |
| [**Ganymede**](ganymede.md) (Jupiter) | SES-imagotag V300 7.4" BWRY (GU140, RFRTx026D) | EFR32FG22C121 (Cortex-M33) | IEEE 802.15.4, ch 25, PAN 0x535A | `silabs/label` (`silabs`, alias `ganymede`) | `shelfkit-silabs-*.hex` | SWD (unlock = mass erase first) | Juno | Skeleton firmware; none flashed; no working SWD probe yet |
| *Callisto* (Jupiter) | free: the next SES-imagotag model | | | | | | | |
| [**Saturn**](saturn.md) (moons not assigned yet) | SoluM ZBS243 labels | ZBS243 (8051 + 802.15.4) | IEEE 802.15.4 | `solum/label` (`solum`, alias `saturn`) | `shelfkit-solum-*.hex` | to be decided | Juno | Skeleton; no model chosen |

## Hubs and tools

| Name | Hardware | Radio(s) | Serves | Firmware (`build-all` target) | Release file | Flashed with | Status |
|---|---|---|---|---|---|---|---|
| [**Galileo**](galileo.md) | A Europa board running hub firmware | AX5043, 868 MHz | Europa | `axsem/hub` (`axsem-hub`, alias `galileo`) | `shelfkit-axsem-hub-*.hex` | serial bootloader (server: Flash) | **In service** on COM4, 460800 baud |
| [**Juno**](juno.md) -1 / -2 | CC2531 USB stick | CC2531, 802.15.4 | Ganymede, later Saturn | `texas/hub-cc2531` (`texas-hub-cc2531`, alias `juno`) | `shelfkit-texas-hub-cc2531-*.hex` | CC Debugger + SmartRF Flash Programmer | Built, not flashed |
| [**Voyager**](voyager.md) | RP2350 (Pico 2) + CC2500 + CC1101 modules | CC2500 2.4 GHz, CC1101 868 MHz | Io (hub), Europa (listens only) | `hubs/rp2350` (`rp2350-hub`, alias `voyager`) | `shelfkit-rp2350-hub-*.uf2` | BOOTSEL drive, or open a port at 1200 baud | Built, not run |
| [**Hubble**](hubble.md) | CH552T + INA219 power meter | none | measures any board | `power-meter` (`power-meter`, alias `hubble`) | `shelfkit-power-meter-*.hex` | WCH ROM bootloader (`wchisp`) | Built, not run |
| **Mariner** | CC2510 USB adapter | CC2510, 2.4 GHz | Io | `texas/hub` (`texas-hub`, alias `mariner`) | `shelfkit-texas-hub-*.hex` | CC Debugger | No hardware owned (the "CC2510 adapter" turned out to be a CC2531); Voyager does this job |

## Which hub can talk to which tag

A hub hears only tags with the same air interface. The server drives every hub with the
same line protocol (`P V Q L G S B`, see [wireless-link.md](../wireless-link.md)).

| | Europa | Io | Ganymede | Saturn |
|---|---|---|---|---|
| **Galileo** (AX5043) | yes | | | |
| **Voyager** CC2500 port | | yes | | |
| **Voyager** CC1101 port | listens only (profiles 3/4) | | | |
| **Juno** (CC2531) | | | yes | yes, once `solum/label` has a radio driver |

## Board IDs

Every board has a one-byte **board ID**, defined once in
[`common/shelflink/inc/shelfboard.h`](../../ShelfKit-Firmware/common/shelflink/inc/shelfboard.h).
The high nibble is the planet or class, the low nibble the moon. 0x00 means unknown, 0xFF none.

| ID | Board | | ID | Board |
|---|---|---|---|---|
| `0x11` | Europa | | `0xA1` | Galileo |
| `0x12` | Io | | `0xA2` | Juno |
| `0x13` | Ganymede | | `0xA3` | Voyager |
| `0x14` | Callisto (reserved) | | `0xA4` | Pioneer (reserved, ESP32-S3) |
| `0x20` | Saturn, model not chosen | | `0xA5` | Mariner |
| `0x21`–`0x26` | Saturn moons (reserved, by size) | | `0xE1` | Hubble |

The ID is used in three places:

- **In the image.** Each firmware holds the six bytes `S K B D id id^0xFF` (`SHELF_BOARD_INFO_DEFINE`).
  The project sets the ID with `SHELF_BOARD_ID=SHELF_BOARD_<NAME>` in its
  `sdcc-project.json` / `gcc-project.json` / `CMakeLists.txt`. The build fails without it.
  `build-all.py` checks every image for the ID its project should have.
- **On the air.** Tags from 1.1.0-69 send it in poll byte 23 (`SM_POLL_BOARD`, 24-byte poll).
  Hubs log ` board=hh` on the POLL line and print `board=hh` (their own ID) in their banner.
  The server stores it per tag and shows the name in the tag inspector.
- **For updates.** The server sends an image over the air (single or multicast) only if its ID
  matches the tag's. Tags that have not reported an ID run firmware older than 1.1.0-69, and
  only Europa images may go to them. Images without an ID are refused. `tooling/ota-send.py`
  checks against `--board` (default `11`). A Europa tag from 1.1.0-69 also checks for itself:
  it installs nothing unless the received image holds its own ID (`fw wrong board`).
  Serial and debugger flashing are not checked, so they still work for recovery and downgrades.

## Telling boards apart

- **Europa**: 2.6" BWR, an onsemi AX8052F143 by the panel FPC, an NFC antenna, one CR2450.
- **Io**: 4.4" BWR, two chips: a TI CC2510 and an NXP LPC1114. PCB marked RFRTx006H.
- **Ganymede**: 7.4" BWRY (yellow), L-shaped PCB RFRTx026D, 4× CR2450, `FG22 C121` on the MCU.
  Not the E300 / `EDB2-*` tags (Qualcomm QCC710, BLE): those have no moon yet.
- **Juno**: a CC2531 USB dongle (Zigbee sniffer stick), not a CC2510 adapter: check the chip
  marking.

## Adding a board

1. Pick the planet (by brand) and the next free moon. If the MCU or radio differs from every
   existing moon, it is a new moon.
2. Give it the next free ID in `shelfboard.h` (and `BOARDS` in `ShelfKit-Server/shelfkit/firmware.py`),
   set `SHELF_BOARD_ID` in its project, and put `SHELF_BOARD_INFO_DEFINE;` in one source file.
3. Copy [_template.md](_template.md) to `<moon>.md` and fill in the card at the top.
4. Add a row to the tables above, and an alias in `ShelfKit-Firmware/tooling/build-all.py`
   (`ALIASES`).
5. Add a line to the [fleet skill](../../.agents/skills/shelfkit-fleet/SKILL.md).

The release files keep their old names (`shelfkit-axsem-*`, `shelfkit-texas-*`...). The server
and the tools rely on them, so the moon names are aliases on top, not renames.
