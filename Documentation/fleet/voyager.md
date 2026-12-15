# Voyager — the RP2350 hub (CC2500 + CC1101)

| | |
|---|---|
| **Name** | Voyager (probe) |
| **Board ID** | `0xA3` |
| **Kind** | hub |
| **Model** | Raspberry Pi Pico 2 (RP2350), a CC2500 module on SPI0 and a CC1101 module (868 MHz version) on SPI1 |
| **MCU** | RP2350 (Cortex-M33, Pico SDK 2.x) |
| **Radio** | CC2500: Io's PHY (2.4 GHz, 250 kBaud MSK, ch 125). CC1101: 868/869 MHz 2-FSK 100 kBaud, receive only, decodes Europa's HDLC frames in software |
| **Panel** | none |
| **Power** | USB |
| **Firmware** | `ShelfKit-Firmware/hubs/rp2350` (build-all `rp2350-hub`, alias `voyager`) |
| **Release file** | `shelfkit-rp2350-hub-latest.uf2` (`.hex` beside it for the version check) |
| **Flash with** | hold BOOTSEL while plugging in (or open either port at 1200 baud), then copy the `.uf2` onto the `RP2350` drive |
| **Talks to** | Io (full hub, USB port 1); Europa (listens only, port 2, profiles 3/4) |
| **Status** | Built, not run (2026-12-14) |
| **Units** | Voyager (one, not wired yet) |
| **Skill / deep docs** | [`hubs/rp2350/README.md`](../../ShelfKit-Firmware/hubs/rp2350/README.md): wiring, the sniffer commands, the capture design |

Pins: CC2500 SCK/MOSI/MISO/CS = GP2/3/4/5, CC1101 = GP10/11/12/13, 3.3 V only. The banner
reads `chip=cc2500 ch=125 mcu=rp2350`.
