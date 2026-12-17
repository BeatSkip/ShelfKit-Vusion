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
| [**Europa**](europa.md) (Jupiter) | SES-imagotag Vusion 2.6" BWR (UU340) | AX8052F143 (8051 + AX5043) | 868 MHz FSK, ShelfLink | `jupiter/europa` (`europa`) + `platform/ax8052/bootloader` | `shelfkit-europa-full-*.hex` (first flash), `shelfkit-europa-*.hex` (OTA) | AXSDB debugger (blank board), serial bootloader, OTA | Galileo | **In service:** Europa-3DEA, -E1D6, -5F6C, -55FD |
| [**Io**](io.md) (Jupiter) | SES-imagotag G1 4.4" BWR (RFRTx006H) | CC2510F32 + LPC1114 display co-processor | 2.4 GHz 250 kBaud MSK, ch 125 | `jupiter/io` (`io`); pin finder `jupiter/io-probe` (`io-probe`) | `shelfkit-io-*.hex`, `shelfkit-io-probe-*.hex` | CC Debugger + SmartRF Flash Programmer | Voyager (CC2500) | One unit erased, running g1probe; pins unverified; label not yet run |
| [**Ganymede**](ganymede.md) (Jupiter) | SES-imagotag V300 7.4" BWRY (GU140, RFRTx026D) | EFR32FG22C121 (Cortex-M33) | IEEE 802.15.4, ch 25, PAN 0x535A | `jupiter/ganymede` (`ganymede`) + `platform/efr32xg22/bootloader` (`ganymede-boot`) | `shelfkit-ganymede-full-*.hex` (first flash), `shelfkit-ganymede-*.hex` (OTA) | SWD (Pico debugprobe + pyOCD; unlock = mass erase first), OTA | Juno | 2 units working: radio, compressed images, EM2 sleep and OTA verified |
| *Callisto* (Jupiter) | free: the next SES-imagotag model | | | | | | | |
| [**Saturn**](saturn.md) (moons not assigned yet) | SoluM ZBS243 labels | ZBS243 (8051 + 802.15.4) | IEEE 802.15.4 | `saturn/zbs243` (`saturn`) | `shelfkit-saturn-*.hex` | to be decided | Juno | Skeleton; no model chosen |

## Hubs and tools

| Name | Hardware | Radio(s) | Serves | Firmware (`build-all` target) | Release file | Flashed with | Status |
|---|---|---|---|---|---|---|---|
| [**Galileo**](galileo.md) | A Europa board running hub firmware | AX5043, 868 MHz | Europa | `probes/galileo` (`galileo`) | `shelfkit-galileo-*.hex` | serial bootloader (server: Flash) | **In service** on COM4, 460800 baud |
| [**Juno**](juno.md) -1 / -2 | CC2531 USB stick | CC2531, 802.15.4 | Ganymede, later Saturn | `probes/juno` (`juno`) | `shelfkit-juno-*.hex` | CC Debugger + SmartRF Flash Programmer | Juno-1 in use with Ganymede (fw 1.1.1-71) |
| [**Voyager**](voyager.md) | RP2350 (Pico 2) + CC2500 + CC1101 modules | CC2500 2.4 GHz, CC1101 868 MHz | Io (hub), Europa (listens only) | `probes/voyager` (`voyager`) | `shelfkit-voyager-*.uf2` | BOOTSEL drive, or open a port at 1200 baud | Built, not run |
| [**Hubble**](hubble.md) | CH552T + INA219 power meter | none | measures any board | `telescopes/hubble` (`hubble`) | `shelfkit-hubble-*.hex` | WCH ROM bootloader (`wchisp`) | In use on the bench (fw 1.1.1-71) |
| **Mariner** | CC2510 USB adapter | CC2510, 2.4 GHz | Io | `probes/mariner` (`mariner`) | `shelfkit-mariner-*.hex` | CC Debugger | No hardware owned (the "CC2510 adapter" turned out to be a CC2531); Voyager does this job |

## Which hub can talk to which tag

A hub hears only tags with the same air interface. The server drives every hub with the
same line protocol (`P V Q L G S B`, see [wireless-link.md](../wireless-link.md)).

| | Europa | Io | Ganymede | Saturn |
|---|---|---|---|---|
| **Galileo** (AX5043) | yes | | | |
| **Voyager** CC2500 port | | yes | | |
| **Voyager** CC1101 port | listens only (profiles 3/4) | | | |
| **Juno** (CC2531) | | | yes | yes, once `saturn/zbs243` has a radio driver |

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
  The server stores it per tag and shows the name in the tag inspector. A tag sends it only until a
  hub acknowledges it, then hourly, so a hub that was running before the server swallows the first
  one. Until the tag has reported, the server goes by the radio of the hub that hears it (Galileo:
  Europa, Voyager and Mariner: Io, Juno: Ganymede; `HUB_RADIO_TAG_BOARD` in `app.py`) and the
  inspector says so. A second tag model on one of those radios makes that a guess: revisit it then.
- **For updates.** The server sends an image over the air (single or multicast) only if its ID
  matches the tag's. A tag that has not reported one counts as the board its hub's radio says
  (above), and as a Europa when that is not known either. Images without an ID are refused. `tooling/ota-send.py`
  checks against `--board` (default `11`). A Europa tag from 1.1.0-69 also checks for itself:
  it installs nothing unless the received image holds its own ID (`fw wrong board`). Ganymede's
  application and bootloader both make the same check.
  Serial and debugger flashing are not checked, so they still work for recovery and downgrades.

**ShelfKit-Portable** firmware is not a new board: `shelfkit-portable-ganymede-*.hex` runs on a Ganymede
and uses its ID `0x13`. See [ShelfKit-Portable](../../ShelfKit-Portable/README.md).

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
4. Put its firmware in `ShelfKit-Firmware/<planet>/<moon>/` (a hub in `probes/<name>/`, a tool in
   `telescopes/<name>/`), add it to `TARGETS` in `ShelfKit-Firmware/tooling/build-all.py` (the
   release file becomes `shelfkit-<name>-*`), and, if it is not an AX8052 board, add
   `shelfkit-<name>` to `OTHER_FAMILIES` in `ShelfKit-Server/shelfkit/flasher.py`. Add a row to
   the tables above. For a tag, give its panel a preset in `ShelfKit-Server/shelfkit/displays.py`
   (`BOARD_PRESETS`): it sets the images sent to it and its shape on the Fleet screen.
5. Add a line to the [fleet skill](../../.agents/skills/shelfkit-fleet/SKILL.md).

Folders, build-all targets and release files all carry the fleet name (since 2026-12-15):
`ShelfKit-Firmware/jupiter/europa` → `--targets europa` → `Release/shelfkit-europa-latest.hex`.
Code shared by the boards on one chip lives in `ShelfKit-Firmware/platform/<chip>/`. The old
build-all target names (`axsem`, `texas`, `axsem-hub`...) still work.