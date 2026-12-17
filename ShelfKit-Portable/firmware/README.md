# ShelfKit-Portable firmware

| | |
|---|---|
| `ganymede/` | Ganymede with Bluetooth: build-all target `portable-ganymede`, release file `shelfkit-portable-ganymede-*.hex`, board ID `0x13` |
| `common/ble/` | A small Bluetooth LE peripheral in plain C: `ble_ll` (link layer), `ble_gatt` (ATT and the service). Knows nothing about the chip |
| `tests/` | Those two against a simulated radio and phone: `python ShelfKit-Portable/firmware/tests/run.py` |

## How it works

The normal Ganymede firmware sleeps between hub check-ins. This build fills that time with one
advertisement a second, sleeping (EM2) in between. The radio is borrowed from the 802.15.4 driver
(`rf_rail_borrow`) and given back before the next check-in.

When a phone connects, the tag stays awake, and **hub check-ins wait until it leaves**: when the app is
done, or after 60 s of silence. Pictures go through the same code as pictures from the hub. The
redraw takes about 22 s; the connection is kept up from the radio interrupt meanwhile.

`ganymede/src/ble_radio.c` does the timing with RAIL, `portable.c` the advertising, the session and
the INFO and STATUS values. See [PROTOCOL.md](../PROTOCOL.md).

## Left out on purpose

Pairing and encryption, the 2M and coded PHYs, longer packets (DLE), channel selection #2, more than
one connection. Without encryption anyone nearby can change the picture, so `bt_message()` in
Ganymede's `main.c` lets only picture messages through.

## Not proven yet

Nothing here has run on a tag. Check in this order:

1. Does a scanner see `Ganymede-XXXX`? This settles whether RAIL's Bluetooth mode works on an FG22.
2. Does a connection last longer than 10 s? The reply must start 150 µs after the phone's packet.
3. Does a picture arrive, and does the connection survive the redraw?
4. Does the tag still check in with Juno afterwards?
5. Sleep current with advertising, with Hubble.

## Another board

It needs a 2.4 GHz radio that can do Bluetooth LE. Of the fleet that is only the EFR32 family; the
CC2510 (Io) and AX5043 (Europa) cannot. Add a folder next to `ganymede/` with its own `ble_radio.c`.
