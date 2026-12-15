# jupiter/ganymede — tag firmware for Silicon Labs EFR32FG22 tags

> Fleet name: **Ganymede**. Board card and which firmware goes where: [Documentation/fleet/ganymede.md](../../../Documentation/fleet/ganymede.md)

**Status (2026-12-15): verified on real RFRTx026D hardware.** The tag checks in over IEEE 802.15.4
(RAIL) with the Juno-1 hub, receives compressed images, keeps its node id and poll interval in SPI
flash, sleeps in EM2 between polls and updates over the air through its own bootloader. Not yet
bench-verified: the uncompressed image fallback, NFC write, flash dump and wipe. Sleep current is not
measured. Details: [bring-up guide](../../../Documentation/ganymede-bringup.md).

## The chip

The **EFR32FG22** (Flex Gecko, series 2): an Arm Cortex-M33 at up to 76.8 MHz with a
2.4 GHz radio. The project assumes the **EFR32FG22C121F256** (256 KB flash, 32 KB RAM, the
V300 7.4"; the same marking also comes with 512 KB, so read DEVINFO MSIZE); for
another part change the memory sizes in [`linker/efr32fg22.ld`](linker/efr32fg22.ld) and
`flash_size` / `ram_size` in [`gcc-project.json`](gcc-project.json).

## Its hub

The Axsem tags talk sub-GHz (AX5043); the FG22 talks **2.4 GHz**. Its hub is a CC2531 USB
stick speaking IEEE 802.15.4: [`probes/juno`](../../probes/juno/README.md). The tag
sends plain 802.15.4 data frames on channel 25 (RAIL `RAIL_IEEE802154_Config2p4GHzRadio`),
PAN `0x5300 | net`, 16-bit addresses, the ShelfLink frame as payload; the layout is in that
README. The tag model is the SES-imagotag V300 7.4" BWRY
([Documentation/fleet/ganymede.md](../../../Documentation/fleet/ganymede.md)),
whose MCU is the **EFR32FG22C121** (QFN40, 256 KB flash on the boards read so far).

## Build

It needs the **Arm GNU Toolchain** (`arm-none-eabi-gcc`), which SDCC does not cover.
`build-all.py` looks on `PATH`, then in the default Arm GNU Toolchain and Simplicity Studio
install folders, and stops with an install hint when it finds none:

```
winget install Arm.GnuArmEmbeddedToolchain
python ShelfKit-Firmware/tooling/build-all.py --targets ganymede,ganymede-boot
```

That writes `Release/shelfkit-ganymede-full-latest.hex` (bootloader + application, first flash over SWD)
and `Release/shelfkit-ganymede-latest.hex` (application only, at `0x4000`, for OTA). The project is
described in `gcc-project.json` (not `sdcc-project.json`): sources and includes as in the SDCC
projects, plus `libraries` (RAIL), `cflags`, `ldflags` and the linker script. The `SKFW` version marker
([`src/fwinfo.c`](src/fwinfo.c)) sits in its own `.fwinfo` section, kept by the linker script.

Build options: `--define GANYMEDE_EM1_SLEEP=1` (EM1 instead of EM2, so SWD attaches at any time) and
`--define SHELF_SERVICE_SCREEN=0` (no service screen at power-on).

## Source map

| Files | What |
|---|---|
| `src/main.c` | check-in loop, image and command handling |
| `src/rf_rail.c`, `src/rail_shim.c`, `src/sl_efr32.c` | RAIL 802.15.4, the symbols RAIL needs, ShelfLink |
| `src/eco_rx.c`, `src/epd_bwry.c`, `src/svc.c` | ECO decoder, panel driver, power-on service screen |
| `src/pm.c`, `src/hal.c` | BURTC and EM2 sleep, clocks, GPIO, LEDs, sensors |
| `src/idrec.c`, `src/fw_rx.c`, `src/spiflash.c`, `src/nfc.c` | identity record, OTA receiver, SPI flash, NFC |
| [`../../platform/efr32xg22/`](../../platform/efr32xg22) | 16 KB bootloader, OTA flash map, RAIL library |

## What is shared

- `common/shelflink/sl_proto.c`: frame build/parse and the duplicate filter.
- `shelflink.h`, `shelfmsg.h` (message layouts), `shelfboard.h` (board IDs) and `shelfver.h` (version
  marker).

The shared headers use SDCC's 8051 keywords (`__xdata`, `__code`);
[`include/libmftypes.h`](include/libmftypes.h) defines them away for the Cortex-M.

## Flashing

Over SWD with a Raspberry Pi Pico running `debugprobe` (CMSIS-DAP v2) and `pyocd` using the
Silicon Labs `GeckoPlatform_EFR32FG22_DFP` CMSIS pack:

```
pyocd flash --pack SiliconLabs.GeckoPlatform_EFR32FG22_DFP.pack \
    -t efr32fg22c121f256gm40 -f 1000000 -O adi.v5.max_invalid_ap_count=0 \
    Release/shelfkit-ganymede-full-latest.hex
```

After that, updates go over the air with the application hex. A locked (stock) tag needs the
[mass-erase unlock](../../../Documentation/ganymede-bringup.md#unlock-irreversible) first.
