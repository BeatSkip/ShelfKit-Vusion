# Io — SES-imagotag G1 4.4" BWR

| | |
|---|---|
| **Name** | Io (Jupiter = SES-imagotag) |
| **Board ID** | `0x12` (`jupiter/io` and `jupiter/io-probe`) |
| **Kind** | tag |
| **Model** | G1 4.4" BWR, PCB RFRTx006H |
| **MCU** | TI CC2510F32 (8051, 32 KB flash, 4 KB RAM) for the radio, plus an NXP LPC1114F/302 display co-processor with its own MX25V8006E flash. The CC2510 never touches the panel. |
| **Radio** | CC2510, 2.4 GHz, 250 kBaud MSK, 2400 MHz + ch 125 × 199.95 kHz, sync D3 91, whitening, CRC-16 (`platform/cc25xx/shared/cc_rf`). The stock protocol (AES) is not used. |
| **Panel** | 400 × 300, black/white/red, driven through the LPC1114 over a one-way 5-wire link |
| **Power** | 2× CR2450 |
| **Firmware** | `ShelfKit-Firmware/jupiter/io` (build-all `io`); pin finder `jupiter/io-probe` (`io-probe`) |
| **Release file** | `shelfkit-io-latest.hex`, `shelfkit-io-probe-latest.hex` |
| **Flash with** | CC Debugger + TI SmartRF Flash Programmer: `SmartRFProgConsole S EPV F="Release\shelfkit-io-latest.hex"`. The first flash erases the stock firmware and the debug lock for good. |
| **Talks to** | Voyager (CC2500 port); `probes/mariner` if a CC2510 adapter is ever bought |
| **Status** | 2026-12-13: one unit erased and running g1probe, output not read yet. CC2510-side pins (`jupiter/io/include/board.h`) **unverified**. `jupiter/io` built, never run. The server knows its 400×300 panel (Fleet screen) but refuses to send it images: the red-first encoding is not written. |
| **Units** | one, not yet given an id |
| **Skill / deep docs** | the notes below; `jupiter/io`, `jupiter/io-probe` and `probes/voyager` READMEs |

## Research notes

Status 2026-12-12: research done, pins on the CC2510 side **not yet measured**. Firmware to
find them is in `ShelfKit-Firmware/jupiter/io-probe`; the radio hub is `probes/mariner`.

### The board (PCB RFRTx006H)

| Part | What | Source |
|---|---|---|
| Radio MCU | **TI CC2510F32** (8051, 2.4 GHz, 32 KB flash, 4 KB RAM), QFN-36 | marking on [atc1441's photo][photo] |
| Crystals | 26.000 MHz (printed on the can), 32.768 kHz on P2_3/P2_4 | [photo] |
| Display co-processor | **NXP LPC1114F/302** (Cortex-M0) next to the 40-pin panel FPC | [photo] |
| Co-processor flash | Macronix MX25V8006E (8 Mbit), beside the LPC1114 | [photo] |
| Panel | 400 x 300, black / white / red | [atc1441 ESP32 demo][ino] |
| Power | 2 x CR2450, 3 V | product sheets |
| Debug lock | stock tags ship locked; a chip erase clears flash **and** the lock, so custom firmware needs no glitching (dumping the stock firmware would) | [Zeus WPI][zeus], CC2510 datasheet |

The important difference from every other open CC2510 Imagotag project (GL120 / GU140 /
GL420 / GL440, which drive an IL0373 directly): **the CC2510 never talks to the panel**.
It sends the picture to the LPC1114 over a one-way 5-wire link.

### The co-processor link

From atc1441's working driver ([G1_Driver.cpp][drv]), which drives the LPC1114 from an ESP32
with the CC2510 removed:

1. EN high, 300 ms; CS high, 300 ms; CS low, 1 ms
2. send `0x88`, `<temperature>` (0x50 nominal, lower = colder = longer drive)
3. BUSY must be high now, then falls within ~1 s
4. 300 lines x 50 bytes of the **red** plane, then 300 x 50 of the **black** plane; after each
   line wait 1 ms, then for BUSY low (not after the very last line)
5. 50 ms, CS high: the refresh runs while BUSY is high; then EN low, CS low

SPI mode 0, MSB first, <= 3 MHz, ~10 us between bytes. A 1 bit is ink in both planes.
Implemented in `ShelfKit-Firmware/platform/cc25xx/shared/g1epd`.

### CC2510 pins

| Signal | Best guess | Confidence |
|---|---|---|
| CS | P0_1 (QFN pin 6) | visual trace of the photo, unverified |
| BUSY | P1_2 (pin 1) | visual trace, unverified |
| EN | P0_0 (pin 5) and P1_0 (pin 4), bridged ("bridge both points" on the photo) | visual trace, unverified |
| CLK / MOSI | inner layers; USART0 alt.1 (P0_5 / P0_3) or USART1 alt.2 (P1_5 / P1_6) likely | guess |
| Debug | P2_1 = DD, P2_2 = DC, RESET_N; VCC, GND | CC2510 datasheet |
| NFC, LEDs | unknown | - |

The visual trace (from the Gemini Neon research pass) is not good enough to build on: confirm
with `jupiter/io-probe` (which tries exactly these first) or with a meter from atc1441's labelled
pads (EPD_CLK, EPD_MOSI, EPD_Busy, EPD_Enable, EPD_CS) to the CC2510's pins.

### Radio

The stock protocol (2.4 GHz, 11 channels 2404-2479 MHz, AES) is undocumented and not needed:
ShelfKit runs its own link. CC2510 tags and the CC2510 hub share the PHY in
`platform/cc25xx/shared/cc_rf` (2400 MHz + channel x 200 kHz, default channel 125 = 2425 MHz,
250 kbit/s MSK, CRC-16) and the same ShelfLink frames as the 868 MHz Axsem fleet, so the
server sees the same `POLL` lines and sends the same `S`/`B` commands.

**A CC2511 dongle is not a drop-in hub.** It has a 48 MHz crystal (every frequency and data
rate register differs) and native USB instead of a UART; `probes/mariner` is written for a CC2510
with a 26 MHz crystal behind a USB-serial chip.

### Flashing

CC Debugger + SmartRF Flash Programmer (installed: `SmartRFProgConsole.exe`):

```
SmartRFProgConsole S EPV F="Release\shelfkit-io-probe-latest.hex"    # erases the stock firmware
SmartRFProgConsole S R F="dump.hex"                                  # read back (unlocked chips)
```

"No System-on-Chip was detected" means no target voltage or no contact: the CC Debugger does
not power the tag, so insert the batteries (or feed 3 V at the battery contacts), and check
VCC sense, DD, DC, RESET and GND on the header.

### Power mode 2 and flash (CC2510, from TI's documents)

Collected by a Gemini Neon research pass, used in `jupiter/io/src/pm.c` and `idrec.c`:

- **PM2 entry** (SWRZ014D issue 1, "part may hang in power mode"): from the HS RC oscillator,
  26 MHz crystal powered down, flash cache off (`MEMCTR |= 2`), `SLEEP = 0x06`, 3 NOPs, then a
  DMA block transfer of `06 06 06 06 06 06 04` into `X_SLEEP` (0xDFBE) started by
  `DMAREQ = 1` right before `PCON |= 1`. The ST ISR clears `STIF`, then `WORIRQ = 0x10`, then
  `SLEEP.MODE`.
- **Sleep timer** (SWRS055G 12.8): `WORCTRL = 0x04` (reset, WOR_RES 0, reserved bits 000),
  wait two `WORTIME0` edges, then `WORCTRL = 0x03` (1 s per count), `WOREVT1:WOREVT0 = s`.
  `CLKCON.OSC32K` can only be changed on the HS RC oscillator and reads 1 again after PM2.
  The 32 kHz crystal needs ~400 ms and has no ready bit.
- **Lost in PM2**: XRAM 0xFDA2-0xFEFF (link with `--xram-size 3490`), `FSCAL3/2/1`, `RFD`,
  Timer 2, AES, the HS RC calibration, `SLEEP.MODE`, `FCTL` write/erase bits.
- **Back to 26 MHz** (SWRZ014D issue 3): `XOSC_STB` can rise early; wait > 1 ms before switching.
- **PM2 current**: 0.5 uA typ (RC 32 kHz); a little more with the crystal, not specified.
- **Flash**: 32 pages x 1 KB, erase 20 ms, 16-bit word writes, `FWT = 0x23` at 26 MHz,
  `FADDRH:FADDRL` = byte address / 2, DMA trigger 18 into `X_FWDATA` (0xDFAF). The lock bits
  are in a separate information page, so page 31 is safe to use.

Sources: [SWRS055G](https://www.ti.com/lit/ds/swrs055g/swrs055g.pdf),
[SWRZ014D](https://www.ti.com/lit/er/swrz014d/swrz014d.pdf),
[SWRA124](https://www.ti.com/lit/ug/swra124/swra124.pdf), TI SWRC117 examples
(`powermode2.c`, `flash_dma.c`), [dmitrygr einkTags](https://github.com/skiphansen/dmitrygr-einkTags).

### Server side, still to do

`displays.py` has the panel (`g1-4.4-bwr`, 400x300), so Io has its own shape on the Fleet screen.
Its encoding `bwr-red-first` does not exist yet, so a push is refused. The push pipeline (png2epd,
eco, preview, hubhost) needs planes sent red first, and a tag that streams chunks straight into
the co-processor (it has 4 KB RAM for a 30 KB frame), so chunks must arrive in order.

[photo]: https://github.com/atc1441/E-Paper_Pricetags/blob/main/Imagotag_G1_4.4_BWR/Imagotag_G1_4.4_BWR_Solder_Connection.jpg
[ino]: https://github.com/atc1441/E-Paper_Pricetags/blob/main/Imagotag_G1_4.4_BWR/BWR_4.4_Arduino_ESP32/BWR_4.4_Arduino_ESP32.ino
[drv]: https://github.com/atc1441/E-Paper_Pricetags/blob/main/Imagotag_G1_4.4_BWR/BWR_4.4_Arduino_ESP32/G1_Driver.cpp
[zeus]: https://zeus.ugent.be/blog/22-23/reverse_engineering_epaper/
