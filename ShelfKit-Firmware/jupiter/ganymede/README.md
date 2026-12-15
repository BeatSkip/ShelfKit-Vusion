# jupiter/ganymede — tag firmware for Silicon Labs EFR32FG22 tags (skeleton)

> Fleet name: **Ganymede**. Board card and which firmware goes where: [Documentation/fleet/ganymede.md](../../../Documentation/fleet/ganymede.md)

**Status: a buildable skeleton.** A vector table, a reset handler, the shared ShelfLink
frame code and a main loop: no clocks, GPIO, radio, panel, flash, sleep or OTA yet. The
first tag is the SES-imagotag V300 7.4" BWRY (PCB RFRTx026D); [`include/board.h`](include/board.h)
holds its pins from public reverse-engineering work, not yet checked on our own tags.

## The chip

The **EFR32FG22** (Flex Gecko, series 2): an Arm Cortex-M33 at up to 76.8 MHz with a
2.4 GHz radio. The project assumes the **EFR32FG22C121F256** (256 KB flash, 32 KB RAM, the
V300 7.4"; the same marking also comes with 512 KB, so read DEVINFO MSIZE); for
another part change the memory sizes in [`linker/efr32fg22.ld`](linker/efr32fg22.ld) and
`flash_size` / `ram_size` in [`gcc-project.json`](gcc-project.json).

## Its hub

The Axsem tags talk sub-GHz (AX5043); the FG22 talks **2.4 GHz**. Its hub is a CC2531 USB
stick speaking IEEE 802.15.4: [`probes/juno`](../../probes/juno/README.md). The tag
must send plain 802.15.4 data frames on channel 25 (RAIL `RAIL_IEEE802154_Config2p4GHzRadio`),
PAN `0x5300 | net`, 16-bit addresses, the ShelfLink frame as payload; the layout is in that
README. The first tag model is the SES-imagotag V300 7.4" BWRY
([Documentation/fleet/ganymede.md](../../../Documentation/fleet/ganymede.md)),
whose MCU is the **EFR32FG22C121** (QFN40, 256 KB flash on the boards read so far).

## Build

It needs the **Arm GNU Toolchain** (`arm-none-eabi-gcc`), which SDCC does not cover.
`build-all.py` looks on `PATH`, then in the default Arm GNU Toolchain and Simplicity Studio
install folders, and stops with an install hint when it finds none:

```
winget install Arm.GnuArmEmbeddedToolchain
python ShelfKit-Firmware/tooling/build-all.py --targets silabs --no-record
```

That writes `Release/shelfkit-ganymede-latest.hex` and its `.map`. The project is described in
`gcc-project.json` (not `sdcc-project.json`): sources and includes as in the SDCC projects,
plus `cflags`, `ldflags` and the linker script. The `SKFW` version marker
([`src/fwinfo.c`](src/fwinfo.c)) sits in its own `.fwinfo` section, kept by the linker script.

## What is shared

- `common/shelflink/sl_proto.c`: frame build/parse and the duplicate filter.
- `shelflink.h`, `shelfmsg.h` (message layouts) and `shelfver.h` (version marker).

The shared headers use SDCC's 8051 keywords (`__xdata`, `__code`);
[`include/libmftypes.h`](include/libmftypes.h) defines them away for the Cortex-M.

## Flashing

Over SWD with a J-Link (Simplicity Commander: `commander flash shelfkit-ganymede-latest.hex`)
or any CMSIS-DAP probe with OpenOCD/pyOCD. No ShelfKit bootloader for it yet; Silicon Labs'
Gecko bootloader is the obvious base for OTA later.

## Next steps

1. Pick the tag model; fill in `board.h` from the real board.
2. Bring in the Gecko SDK (emlib for CMU/GPIO/USART, RAIL for the radio) and its startup file.
3. Radio driver matching a 2.4 GHz hub, then the poll loop from `jupiter/europa/src/main.c`.
4. Panel driver, EM2 sleep with the BURTC, SPI flash, ID record, bootloader.
