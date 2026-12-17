# Ganymede — SES-imagotag V300 7.4" BWRY

| | |
|---|---|
| **Name** | Ganymede (Jupiter = SES-imagotag) |
| **Board ID** | `0x13` |
| **Kind** | tag |
| **Model** | V300 7.4 BWRY GU140, FCC model EDG3-0740-A, PCB RFRTx026D |
| **MCU** | Silicon Labs EFR32FG22C121F256GM40 (Cortex-M33, QFN40, 256 KB flash, 32 KB RAM), HFXO 38.4 MHz |
| **Radio** | EFR32 RAIL, IEEE 802.15.4 O-QPSK 250 kbit/s, ch 25 (2475 MHz), PAN 0x535A |
| **Panel** | Pervasive Displays E2741QS0B3, 7.4" black/white/red/yellow (Spectra 4), 24-pin FPC |
| **Power** | 4× CR2450 |
| **Firmware** | `ShelfKit-Firmware/jupiter/ganymede` (build-all `ganymede`) + `platform/efr32xg22/bootloader` (`ganymede-boot`) |
| **Release file** | `shelfkit-ganymede-full-latest.hex` (first flash), `shelfkit-ganymede-latest.hex` (OTA) |
| **Flash with** | SWD (SWCLK PA01, SWDIO PA02, nRESET): Raspberry Pi Pico running `debugprobe` + pyOCD, or J-Link / Simplicity Commander. The first step is a mass-erase unlock, which removes the stock firmware for good. Later updates go over the air. See [the bring-up guide](../ganymede-bringup.md#swd-wiring-unlock-flashing). |
| **Other firmware** | [ShelfKit-Portable](../../ShelfKit-Portable/README.md) (build-all `portable-ganymede`, `shelfkit-portable-ganymede-*.hex`): the same plus Bluetooth for a phone app. Same board ID and bootloader, so either replaces the other over the air. Not yet run on a tag. |
| **Talks to** | Juno |
| **Status** | Working (2026-12-15): 4-colour refresh, radio link to Juno-1, compressed images, identity record, EM2 sleep and wireless OTA verified. Sleep current not measured. |
| **Units** | 2, both unlocked: node id `6C87` (EUI-64 `7C:31:FA:FF:FE:51:68:29`); node id `B0CD` (EUI-64 `7C:31:FA:FF:FE:51:B4:63`), flashed with 1.1.1-70 on 2026-12-16, verified with Juno-1 on 2026-12-17: radio, compressed image, 20.0 s refresh |
| **Skill / deep docs** | [ganymede-bringup.md](../ganymede-bringup.md); [`jupiter/ganymede` README](../../ShelfKit-Firmware/jupiter/ganymede/README.md) |

Pinout, wiring, unlock, panel protocol, radio framing and the build/test workflow are all in
**[../ganymede-bringup.md](../ganymede-bringup.md)**. This page keeps what identifies the board and
where the facts came from.

## Hardware

- Label: **V300 7.4 BWRY GU140**, ID `9900E713`, S/N `07M74S03308-P511543243`, made in Vietnam.
  FCC model **EDG3-0740-A** (FCC ID 2ACQM-EDG3-0740-A).
- PCB **RFRTx026D** (imagotag), L-shaped, 2 layers, 4× CR2450.
- MCU marking `FG22 C121GG CD2G5G 2527` (ours: week 27 of 2025). The marking does not give the flash
  size: read `DEVINFO->MSIZE`.
- Not to be confused with the E300 / `EDB2-*` tags (Qualcomm QCC710, BLE).

## Gotchas

- A tag that has not told the server its board yet is taken as a Ganymede when Juno hears it. An
  image of another size is dropped by the tag without a refresh, although the hub reports it sent. The
  server sees that in the tag's next report and shows **Picture not shown**; firmware from 1.1.1-72 also
  says why (wrong size, or it did not arrive in one piece).
- The unlock is a mass erase: the stock firmware is gone for good (the UserData page survives).
- While locked, the stock firmware drops into EM4 fast: attach right after power-up.
- PC06 and PA06 are **low = on**; drive no pin high into an unpowered chip.
- Never write NTAG block 0 or `0x0C`–`0x0E`.
- Stop `TIMER0` and wait for it before disabling it, or it BusFaults.

## Stock radio

The stock firmware uses a proprietary, encrypted 2.4 GHz FSK protocol (11 channels of 1 MHz);
nothing about it is public. ShelfKit replaces it with IEEE 802.15.4 through RAIL; the hub is [Juno](juno.md).

## Sources

The board photos in [photos/](../photos/) (IMG20261208202615 … IMG20261208204840), the SWD pad
markup [v300-swd-pads.png](../photos/v300-swd-pads.png) (positions transferred from TenOfNine and
dovjonu; nRESET approximate), and public work on the same PCB:

- dovjonu's OpenEPaperLink port: <https://gist.github.com/dovjonu/eb298c18211ce074800050219e103dd5>
  (`rfrtx026d-oepl-wip.patch`: `oepl_efr32_hwtypes.c` pin map, `oepl_display_driver_pdbwry.c`)
- TenOfNine: <https://github.com/TenOfNine/imagotag-vusion-esl-reverse-engineering>
  (`docs/pinout.md`, `docs/panel-protocol.md`, `hardware/measurements.md`)
- georgestephanis (2.1" sibling, unlock tooling): <https://github.com/georgestephanis/hacking-imagotags>
- Pervasive Displays `Pervasive_BWRY_Medium.cpp` and the "BWRY Medium update procedure" app note
