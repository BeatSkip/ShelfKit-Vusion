# Juno — the CC2531 hub (IEEE 802.15.4)

| | |
|---|---|
| **Name** | Juno-1, Juno-2 (probe) |
| **Board ID** | `0xA2` |
| **Kind** | hub |
| **Model** | TI CC2531 USB dongle (CC2531EMK or a clone, the common Zigbee sniffer stick) |
| **MCU** | CC2531F256: 8051, 32 MHz, 256 KB flash, 8 KB RAM, native USB |
| **Radio** | IEEE 802.15.4 O-QPSK 250 kbit/s, ch 25 (2475 MHz), PAN 0x535A, plain data frames (FCF 0x8841), no 802.15.4 ACKs |
| **Panel** | none |
| **Power** | USB |
| **Firmware** | `ShelfKit-Firmware/texas/hub-cc2531` (build-all `texas-hub-cc2531`, alias `juno`) |
| **Release file** | `shelfkit-texas-hub-cc2531-latest.hex` |
| **Flash with** | CC Debugger on the stick's debug header + TI SmartRF Flash Programmer (`SmartRFProgConsole S EPV F=...`) |
| **Talks to** | Ganymede; Saturn moons later |
| **Status** | Built, not flashed (2026-12-14) |
| **Units** | Juno-1: IEEE address 00:12:4B:00:1C:D4:A8:B5. Juno-2: not read yet |
| **Skill / deep docs** | [`texas/hub-cc2531/README.md`](../../ShelfKit-Firmware/texas/hub-cc2531/README.md) |

USB: CDC-ACM, VID 0x0451 PID 0x16A8, no driver needed. The serial number is the IEEE
address, so each stick keeps its own COM port. The banner reads `radio=cc2531 ch=25`.
A CC2531 cannot talk to Io: the CC2510 uses MSK, not O-QPSK.
