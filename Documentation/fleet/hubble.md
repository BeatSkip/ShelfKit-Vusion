# Hubble — the USB power meter (CH552T + INA219)

| | |
|---|---|
| **Name** | Hubble (telescope) |
| **Board ID** | `0xE1` |
| **Kind** | tool |
| **Model** | WCH CH552T (TSSOP-20) + TI INA219 current/voltage sensor on bit-banged I2C |
| **MCU** | CH552T: 8051, 24 MHz, 16 KB flash (14 KB usable), 1 KB XRAM, native USB |
| **Radio** | none |
| **Panel** | none |
| **Power** | USB |
| **Firmware** | `ShelfKit-Firmware/power-meter` (build-all `power-meter`, alias `hubble`) |
| **Release file** | `shelfkit-power-meter-latest.hex` |
| **Flash with** | the WCH ROM bootloader: hold P3.6 (UDP) high while plugging in, then `wchisp flash Release/shelfkit-power-meter-latest.hex` or WCHISPTool. After that, `BOOT` over its COM port enters the bootloader |
| **Talks to** | the PC over USB CDC; measures any board placed in its supply path |
| **Status** | Built, not run |
| **Units** | Hubble (one) |
| **Skill / deep docs** | [`power-meter/README.md`](../../ShelfKit-Firmware/power-meter/README.md): wiring, shunt choice, commands |
