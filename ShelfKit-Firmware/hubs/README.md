# hubs/: standalone hubs

A hub here is a **bridge**: a host MCU with USB plus one or more off-the-shelf radio modules,
none of it tag hardware. Each hub is its own project with its own toolchain.

Hubs that run on a tag's chip stay with that chip family, because they share the radio
driver with the tag firmware, and the two ends of a link must not drift apart:

| Hub | Where | Why there |
|---|---|---|
| AX8052 hub | `axsem/hub` | It runs on a Vusion tag board and uses `axsem/shared` (axradio, shelflink). |
| CC2510 hub | `texas/hub` | It uses the `texas/shared/cc_rf` PHY of `texas/label`. |
| CC2531 hub | `texas/hub-cc2531` | It uses `texas/shared` (cc_hal, usb_cdc, 802.15.4 cc_rf). |
| RP2350 hub | `hubs/rp2350` | Standalone: RP2350 + CC2500 + CC1101 over SPI, Pico SDK. |

Every hub speaks the same host line protocol (`P V Q L G S B`, see `axsem/hub/src/main.c`),
so ShelfKit-Server drives them all the same way.
