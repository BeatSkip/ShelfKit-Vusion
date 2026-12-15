# probes/mariner — ShelfKit hub on a CC2510 USB adapter (2.4 GHz)

> Fleet name: **Mariner** (board ID 0xA5; no hardware owned, Voyager serves Io). Board card and which firmware goes where: [Documentation/fleet/README.md](../../../Documentation/fleet/README.md)

The hub for CC2510 tags (the SES-imagotag G1 4.4"). It does what `probes/galileo` does and speaks
**the same host protocol**, so ShelfKit-Server drives it unchanged: add it as a hub pane on
the adapter's serial port, 115200 baud.

- Always listening; every tag `POLL` is answered at once (`POLL_RSP`: RSSI, pre-arm flag,
  delay hint) and then printed as `RSP ...` / `POLL src=...`.
- `P`, `V`, `Q`, `L`, `G`, `S`, `B` as on the Axsem hub (see `src/main.c` and
  [wireless-link.md](../../../Documentation/wireless-link.md)). `D` answers `ERR cmd`: the
  adapter has no panel. The banner says `dump=1 batch=1 show=0 ... radio=cc2510 ch=<n>`.
- Host bytes land in a 256-byte interrupt ring, so a command sent while the hub is printing
  is not lost (the Axsem hub has only the one-byte holding register).

## Hardware assumptions — check against your adapter

| What | Default | Change with |
|---|---|---|
| Chip / crystal | CC2510, 26 MHz | a CC2511 (48 MHz, native USB) needs a different clock, radio config and a USB CDC stack — not supported |
| Host UART | USART0 alt.1: TX P0_3, RX P0_2 | `-DCC_UART=1` for USART1 alt.2 (TX P1_6, RX P1_7) |
| LEDs | green P1_0, red P1_1, active high | `HUB_LED_GREEN` / `HUB_LED_RED` / `HUB_LED_ACTIVE_HIGH` in `include/shelf_config.h` (0xFF = none) |
| Radio | channel 125 (2425 MHz), ~0 dBm | `-DCC_RF_CHANNEL=n`, `-DCC_RF_PA=0xFF`; tags must match |

## Build and flash

```
python ShelfKit-Firmware/tooling/build-all.py --targets mariner
"C:\Program Files (x86)\Texas Instruments\SmartRF Tools\Flash Programmer\bin\SmartRFProgConsole.exe" S EPV F="Release\shelfkit-mariner-latest.hex"
```

Code ~8.5 KB of 32 KB, XRAM ~2.3 KB of 3.75 KB.

## Not verified on hardware yet

Built, not run. First checks on the adapter: the banner and `PONG` on the serial port (UART
pins, baud), the green boot flash (LED pin), `radio ok` (the CC2510 answered PARTNUM).
The radio register set is SmartRF Studio's 250 kBaud MSK preset recomputed for 2400 MHz;
see the `check` comments in `../../platform/cc25xx/shared/cc_rf/cc_rf.c`.
