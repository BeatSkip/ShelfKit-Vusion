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
| **Firmware** | `ShelfKit-Firmware/telescopes/hubble` (build-all `hubble`) |
| **Release file** | `shelfkit-hubble-latest.hex` |
| **Flash with** | the WCH ROM bootloader: hold P3.6 (UDP) high while plugging in (or 1200-baud touch from `ch55xduino`), then `python ShelfKit-Firmware/telescopes/hubble/flash.py --port COMx` (needs WinUSB on `4348:55E0` via Zadig) or `wchisp` / WCHISPTool. After that, `BOOT` over its COM port enters the bootloader |
| **USB identity** | `VID_CAFE&PID_4013`, serial `HUBBLE-CH552T`, product `ShelfKit Hubble (INA219)` |
| **Default shunt** | `10 Ω` (`10000 mOhm`, `1.0 µA/LSB`, ±32 mA at default `G 3` ±320 mV PGA) |
| **Talks to** | the PC over USB CDC; measures any board placed in its supply path |
| **Status** | **In service (bench):** flashed & verified `fw=1.1.1-71` on CH552T (`chip=0x52`, `COM8`, USB product `ShelfKit Hubble (INA219)`, serial `HUBBLE-CH552T`), INA219 live at `0x40` with 10 Ω shunt (2026-12-15) |
| **Units** | Hubble (one) |
| **Skill / deep docs** | [`telescopes/hubble/README.md`](../../ShelfKit-Firmware/telescopes/hubble/README.md): wiring, shunt choice, commands |
