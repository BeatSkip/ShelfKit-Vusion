# probes/juno — the 802.15.4 hub on a CC2531 USB stick

> Fleet name: **Juno**. Board card and which firmware goes where: [Documentation/fleet/juno.md](../../../Documentation/fleet/juno.md)

**Status: in use.** Juno-1 serves the Ganymede tags: check-ins, multi-colour pictures and wireless
firmware updates all work over it (2026-12-15). The hub for the EFR32FG22 tags (SES-imagotag
V300 7.4" BWRY, see [Documentation/fleet/ganymede.md](../../../Documentation/fleet/ganymede.md))
on a TI **CC2531** USB dongle (CC2531EMK or a clone, the common Zigbee sniffer stick).

It is the CC2510 hub ([`probes/mariner`](../mariner/README.md)) with three parts swapped:

| | probes/mariner | probes/juno |
|---|---|---|
| chip | CC2510, 26 MHz | CC2531, 32 MHz, 8 KB RAM |
| host link | USART into a USB-serial chip | the CC2531's own USB, CDC-ACM ([`usb_cdc.c`](../../platform/cc25xx/shared/usb_cdc/usb_cdc.c)), and a UART on the side pins, both at once |
| HAL | `cc_hal.c` | `cc253x_hal.c` (same `cc_hal.h` API) |
| radio | `cc_rf.c`: 250 kBaud MSK, proprietary | `cc2531_rf.c`: IEEE 802.15.4 O-QPSK (same `cc_rf.h` API) |

`main.c`, `shelflink.c` and the host line protocol are shared unchanged, so the server
drives it like any other hub: the banner reads `radio=cc2531 ch=25`.

## Radio (what the FG22 tag firmware must match)

- IEEE 802.15.4-2006, 2.4 GHz O-QPSK 250 kbit/s, **channel 25** (2475 MHz), `CC_RF_CHANNEL`.
  On the FG22: RAIL `RAIL_IEEE802154_Config2p4GHzRadio`, channel 25.
- Every frame is a plain 802.15.4 data frame:

  ```
  PHR | 41 88 | seq | PAN lo hi | dst lo hi | src lo hi | ShelfLink frame (≤ 37 B) | FCS
  ```

  FCF `0x8841`: data, PAN id compression, 16-bit dst and src. PAN = `0x5300 | net`
  (`0x535A` for net `0x5A`), dst = ShelfLink node id, src = the sender's node id. FCS is the
  standard CRC-16 (hardware on both chips).
- No 802.15.4 ACKs and no address filtering in hardware: ShelfLink does its own
  acknowledgements and retries, and both ends drop frames for another PAN or node in software.
- Any 802.15.4 sniffer (a second CC2531 with TI's packet sniffer, Wireshark) decodes the
  traffic as data frames.

## Stick pins (TI CC2531EMK)

| | pin |
|---|---|
| USB D+ pull-up | P1_0 (`USB_PULLUP_PIN` in `usb_cdc.h`) |
| green LED | P0_0, active **low** (seen on Juno-2) |
| red LED | P1_1, active high |
| buttons S1 / S2 | P1_2 / P1_3 (unused) |

Clones mostly copy this layout; if green does not light at start-up, check `include/shelf_config.h`.

The LEDs are dark in normal use:

| LED | Means |
|---|---|
| green, 1/4 s | started, radio ok |
| red, on | the clock or the timer did not start |
| red, blinking | the radio did not start |
| red, 1 s | the radio could not send an answer to a tag |

A tag that does not answer is not a fault: the server retries, and shows it. The green flash per check-in is
off; switching the hub LED setting off and on again in the server turns it on until the stick restarts.

## USB

CDC-ACM, VID `0x0451` PID `0x16A8` (TI's CC2531 serial id: Windows 10+ and Linux bind their
built-in CDC drivers, no .inf needed). The product string is "ShelfKit Juno (CC2531)". The serial number string is `JUNO-` plus the
chip's IEEE address (e.g. `JUNO-00124B001CD4A8B5`), so every stick keeps its own COM port name.
(Windows remembers COM numbers per VID/PID/serial; the prefix makes a Juno enumerate as a fresh
device, escaping a COM port number a previous firmware or a Bluetooth port already holds.) The baud rate the host sets is ignored. EP0 32 B,
notification EP2 IN, data EP4 bulk IN/OUT 64 B; polled from the main loop, no USB interrupt.
Host bytes are only taken from the USB FIFO when the 256-byte ring has room, so a fast host
is throttled by USB NAKs instead of losing bytes.

The boot banner goes out before the host has opened the port, so it is lost; the server
asks with `V` anyway.

## Side pins (UART)

The same firmware also listens on the IO connector, with nothing to configure. 115200 8N1, **3.3 V only**:

| Stick | Connect to |
|---|---|
| IO pin 1, P0_2 (RX) | TX of the adapter or Raspberry Pi |
| IO pin 2, P0_3 (TX) | RX of the adapter or Raspberry Pi |
| debug header pin 1 | GND |
| debug header pin 2 | 3.3 V, **only when the stick is not plugged into USB** |

- Both links take commands, a whole line at a time, and both get every line the hub prints. A line that
  stops halfway is dropped after 50 ms when the other link has something to say.
- Use one server at a time: two servers would each see the answers to the other's commands.
- Only the pins' banner says `fastbaud=460800`. The server then switches with `H4` (`H1` goes back). Without
  a `P` or `V` at the new speed within 3 s the hub returns to 115200. Over USB `H` is still `ERR cmd`.
- With nobody on the pins, output for them is dropped and USB runs at full speed. After the first command on
  the pins the hub waits for them, so USB output is as slow as the pins until the next reset.

## Build and flash

```
python ShelfKit-Firmware/tooling/build-all.py --targets juno --no-record
```

→ `Release/shelfkit-juno-latest.hex` (board `ti-cc2531f256`: XDATA from 0x0010
so no variable sits at a NULL address; code is limited to the first 32 KB, enough here).

Flash with a CC Debugger on the stick's 10-pin debug header (this **erases** whatever the
stick ran before, e.g. Z-Stack or the sniffer firmware):

```
"C:\Program Files (x86)\Texas Instruments\SmartRF Tools\Flash Programmer\bin\SmartRFProgConsole.exe" S EPV F="Release\shelfkit-juno-latest.hex"
```

## Next steps

1. Larger frames: 802.15.4 allows about 100 bytes of payload, ShelfLink sends 32. See the open items in
   the [Ganymede bring-up guide](../../../Documentation/ganymede-bringup.md).
2. Juno-2, the second stick, works over USB (1.1.1-73, 2026-12-17: server heartbeat and a check-in from B0CD).
3. The side pins are tested in the 8051 simulator only, not yet on a stick.
