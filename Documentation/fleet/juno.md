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
| **Host link** | USB, or a 3.3 V UART on the side pins (IO 1 = RX, IO 2 = TX, 115200, 460800 on request). Always both on, nothing to set |
| **Power** | USB, or 3.3 V on debug header pin 2 (never both) |
| **Firmware** | `ShelfKit-Firmware/probes/juno` (build-all `juno`) |
| **Release file** | `shelfkit-juno-latest.hex` |
| **Flash with** | CC Debugger on the stick's debug header + TI SmartRF Flash Programmer (`SmartRFProgConsole S EPV F=...`) |
| **Talks to** | Ganymede; Saturn moons later |
| **Status** | **In service (bench):** Juno-1 flashed & verified with `fw=1.1.1-71` (`board=a2`, ch 25 / PAN `0x535A`, USB product `ShelfKit Juno (CC2531)`, serial `JUNO-00124B001CD4A8B5`, clean `COM7`), verified live with Ganymede-6C87 (check-ins, multi-colour ECO image push, 24-bit wireless OTA) (2026-12-15) |
| **Units** | Juno-1: IEEE address 00:12:4B:00:1C:D4:A8:B5 (`JUNO-00124B001CD4A8B5`), flashed with 1.1.1-75 (2026-12-17), not yet seen running it. Juno-2: 00:12:4B:00:0E:89:7B:7C, `JUNO-00124B000E897B7C`, flashed with 1.1.1-75 (2026-12-17), works over USB (`COM13`) |
| **Skill / deep docs** | [`probes/juno/README.md`](../../ShelfKit-Firmware/probes/juno/README.md) |

USB: CDC-ACM, VID 0x0451 PID 0x16A8, no driver needed. Product string is `ShelfKit Juno (CC2531)` and the serial number is `JUNO-` plus the 16-hex-char IEEE address (`JUNO-00124B001CD4A8B5`), so each stick gets its own stable, clash-free COM port. The banner reads `board=a2 led=0 radio=cc2531 ch=25`. LEDs: green for 1/4 s at start-up, red only for a fault.
Note: if the CC Debugger previously talked to a CC2510, press the **Reset** button on the CC Debugger housing after moving the ribbon cable onto Juno so it re-probes and reports `Chip:CC2531`.
Side pins: wiring and limits are in the [Juno README](../../ShelfKit-Firmware/probes/juno/README.md#side-pins-uart). Simulated only, not yet tried on a stick.
A CC2531 cannot talk to Io: the CC2510 uses MSK, not O-QPSK.
