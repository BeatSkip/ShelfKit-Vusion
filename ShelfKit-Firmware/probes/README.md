# probes/: the hubs

Every hub is a space probe (see [Documentation/fleet/README.md](../../Documentation/fleet/README.md)).
A hub that runs on a tag's chip shares that chip's radio driver with the tag firmware through
`platform/<chip>/`, so the two ends of a link cannot drift apart.

| Hub | Board ID | Hardware | Shares |
|---|---|---|---|
| `galileo/` | 0xA1 | a Europa board (AX8052F143) | `platform/ax8052/shared` (axradio, shelflink) with `jupiter/europa` |
| `juno/` | 0xA2 | CC2531 USB stick, 802.15.4 | `platform/cc25xx/shared` (cc_hal, usb_cdc, 802.15.4 cc_rf) |
| `voyager/` | 0xA3 | RP2350 + CC2500 + CC1101 over SPI, Pico SDK | nothing: its own CC2500 driver must match `platform/cc25xx/shared/cc_rf` (Io), its CC1101 decoder the Europa PHY |
| `mariner/` | 0xA5 | CC2510 USB-serial adapter | `platform/cc25xx/shared/cc_rf` with `jupiter/io` |

Every hub speaks the same host line protocol (`P V Q L G S B`, see `probes/galileo/src/main.c`),
so ShelfKit-Server drives them all the same way.
