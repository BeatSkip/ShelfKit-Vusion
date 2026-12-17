# Ganymede bring-up — SES-imagotag V300 7.4" BWRY (RFRTx026D, EFR32FG22)

Developer guide to the board and its firmware, `ShelfKit-Firmware/jupiter/ganymede`. The board card,
label and research sources are in [fleet/ganymede.md](fleet/ganymede.md).

## Status (2026-12-17)

Two units (`6C87`, `B0CD`) unlocked and running ShelfKit's own bare-metal firmware, checking in with the Juno-1 hub.

| Part | State |
|---|---|
| SWD, unlock, flashing | verified |
| HFXO, die temperature, supply voltage, LEDs + charge pump | verified |
| SPI flash (read, erase, program), NFC (read) | verified |
| 7.4" BWRY panel: OTP read, full refresh | verified |
| 802.15.4 radio (RAIL), ShelfLink | verified against Juno-1 ([link](#radio-link-to-juno)) |
| Compressed image transfer (multi-colour ECO) | verified |
| ID / poll-interval record in SPI flash | verified |
| EM2 sleep between polls | verified (60 s cycles); current not measured |
| Bootloader and wireless OTA | verified (`1.1.0-69` to `1.1.1-69`) |
| Uncompressed image transfer (the fallback over 16 KB) | implemented, not bench-verified |
| NFC block write, flash dump and wipe over the air | implemented, not bench-verified |

## Hardware

| Part | What |
|---|---|
| MCU | `EFR32FG22C121F256GM40`: Cortex-M33, QFN40, 256 KB flash, 32 KB RAM |
| Clock | 38.4 MHz HFXO; 32.768 kHz LFXO pads on PD00/PD01 (not used or verified) |
| Panel | Pervasive Displays `E2741QS0B3`, 7.4" Spectra 4 (black/white/yellow/red), 24-pin FPC |
| Flash | Winbond W25Q80, 1 MB SPI NOR, switched supply |
| NFC | NXP NTAG I2C 1k, switched supply |
| LEDs | green, red, blue, white behind a charge pump |
| Power | 4 × CR2450; no buttons |

Identity of our first unit (`6C87`). The second, `B0CD`, has the same `DPIDR`, `PART` and `MSIZE`, and
EUI-64 `7C:31:FA:FF:FE:51:B4:63`:

| Value | |
|---|---|
| SWD `DPIDR` | `0x6BA02477` |
| `DEVINFO->PART` | `0x00160849` |
| `DEVINFO->MSIZE` | `0x00200100` (256 KB flash, 32 KB RAM) |
| EUI-64 | `7C:31:FA:FF:FE:51:68:29` |
| NTAG UID | `04:AD:B9:AA:29:1C:90` |

The chip marking (`FG22 C121GG`) does not give the flash size; a 2.1" tag with the same marking has
512 KB. Read `MSIZE` after the unlock, and for another size change
[`linker/efr32fg22.ld`](../ShelfKit-Firmware/jupiter/ganymede/linker/efr32fg22.ld) and
`flash_size` / `ram_size` in `gcc-project.json`.

## SWD: wiring, unlock, flashing

### Wiring

The probe is a Raspberry Pi Pico running `debugprobe` (CMSIS-DAP v2, USB `2E8A:000C`). The pads are on
the back of the board: see [photos/v300-swd-pads.png](photos/v300-swd-pads.png).

| Board | MCU | Pico |
|---|---|---|
| upper pad | SWDIO, PA02 | GP3 (pin 5) |
| lower pad | SWCLK, PA01 | GP2 (pin 4) |
| via (no pad) | nRESET | GP1 (pin 2) |
| battery contact | 3.3 V | 3V3 |
| battery contact | GND | GND |

### Unlock (irreversible)

The stock firmware ships debug-locked. The only way in is a mass erase through the **DCI**, which
**destroys the stock firmware for good**. The UserData page at `0x0FE00000` survives.

| | |
|---|---|
| Access port | AP1 (the DCI), `DCIID` `0x000DC11D` |
| Read status | command `0xFE010000` |
| Erase and unlock | command `0x430F0000` |

The stock firmware enters EM4 quickly after power-up, and in EM4 the debug port does not answer: only
the first SWD attempt after a power cycle gets through. Start the unlock tool right as the board is
powered, and power-cycle again if it misses.

1. Connect the wires above and have the DCI tool ready (georgestephanis
   [`scripts/dci.py`](https://github.com/georgestephanis/hacking-imagotags), `dci.py erase`).
2. Power the board and send the status command, then the erase command.
3. **Power-cycle the board.** The new lock state applies only after it.

Learned on the second unit:

- **No ACK at all** means either swapped SWDIO/SWCLK or a tag in EM4; they look the same. Check the wires,
  then power-cycle the tag's 3V3 **while the Pico stays on USB** and the tool retries in a loop. Plugging
  in the Pico powers the tag too, but the tag is asleep again before the probe is ready.
- The erase command may time out without a full answer and still have worked: ask for the status again.
- After the erase the status says unlocked, but the AHB-AP still faults ("No cores were discovered")
  until the power cycle. A reset pulse on GP1 was not enough.

With a J-Link instead of a Pico, Simplicity Commander can do the same unlock.

### Flashing

`pyocd` with the Silicon Labs `GeckoPlatform_EFR32FG22_DFP` CMSIS pack (about 35 kB/s at 1 MHz), from
the repo root:

```
pyocd flash --pack SiliconLabs.GeckoPlatform_EFR32FG22_DFP.pack \
    -t efr32fg22c121f256gm40 -f 1000000 -O adi.v5.max_invalid_ap_count=0 \
    Release/shelfkit-ganymede-full-latest.hex
```

`setup.cmd --install` (or `sh setup.sh --install`) installs pyOCD in `.venv` and the pack for it; `--pack`
is then not needed. Run it as `.venv\Scripts\python -m pyocd`. Otherwise `--pack` takes the path of the
downloaded `.pack` file. An I/O error halfway leaves a half-written flash: just run the command again. Pass the same `-t`, `-f` and `-O` options to
`pyocd commander`.

The `-full` hex holds the bootloader and the application: use it for the first flash. The plain
`shelfkit-ganymede-latest.hex` is the application only, at `0x4000`; it is the OTA image and needs the
bootloader already on the chip.

## Pinout

"Verified" means exercised on our unit; the rest comes from the OpenEPaperLink port and TenOfNine's
measurements. The firmware's copy is
[`include/board.h`](../ShelfKit-Firmware/jupiter/ganymede/include/board.h).

| Pin | Function | Peripheral | Active / note | Verified |
|---|---|---|---|---|
| PA00 | flash SCK | USART1 | | yes |
| PA01 | SWCLK | SWD | | yes |
| PA02 | SWDIO | SWD | | yes |
| PA03 | unknown | | NFC field detect? | no |
| PA04 | flash MISO | USART1 | | yes |
| PA05 | flash nCS | GPIO | low = selected | yes |
| PA06 | flash power | GPIO | P-MOSFET, **low = on** | yes |
| PA07 | EPD BUSY | GPIO | **high = ready** | yes |
| PA08 | unknown | | NFC field detect? | no |
| PB00 | flash MOSI | USART1 | | yes |
| PB01 | LED green | GPIO | high = on | yes |
| PB02 | LED red | GPIO | high = on | yes |
| PB03 | LED blue | GPIO | high = on | yes |
| PB04 | LED white | GPIO | high = on | yes |
| PC00 | EPD SDA | USART0 TX / GPIO | bidirectional (3-wire) | yes |
| PC01 | EPD SCK | USART0 CLK / GPIO | | yes |
| PC02 | EPD nCS | GPIO | low = selected | yes |
| PC03 | EPD D/C | GPIO | low = command | yes |
| PC04 | EPD nRST | GPIO | low = reset | yes |
| PC05 | NFC power | GPIO | **high = on**, 10–12 ms warm-up | yes |
| PC06 | EPD power | GPIO | P-MOSFET, **low = on** | yes |
| PC07 | LED charge pump | TIMER0 CC0 | 5 kHz PWM while an LED is lit | yes |
| PD02 | NFC SDA | I2C0 | | yes |
| PD03 | NFC SCL | I2C0 | | yes |

## Peripherals and quirks

The firmware has no Gecko SDK: registers are in `include/efr32fg22.h`. Enable a peripheral's bit in
`CMU->CLKEN0` before touching its registers.

### Clocks

`hal_init()` forces HFXO on and switches `SYSCLK` and `EM01GRPACLK` to 38.4 MHz. If the crystal does
not report ready it stays on the 20 MHz FSRCO, and `hal_init()` returns false. Up to 40 MHz the flash
needs no wait states, so none are configured; running faster needs them set first. Delays use SysTick.

### Die temperature and supply voltage

- **Temperature:** `EMU->TEMP[10:0]` is kelvin in 0.25 K steps. Bench: 23–24 °C.
- **VDD:** `IADC0` converts `AVDD/4` against the 1.21 V `VBGR` reference, 12 bits, so
  `mV = raw × 4840 / 4096`. Bench: 3.328 V from the Pico's 3V3. No pin is involved. **FG22 quirk:**
  leave `IADC0->CFG[0].SCALE` at its factory reset value (`0x8002C000`, OSR2 offset calibration) —
  zeroing it corrupts readings.
- **No `EN_DISABLING` bit on FG22 (Series 2 v1):** unlike newer xG23/xG24 parts, `TIMER0`,
  `USART0/1` and `I2C0` on FG22 have no `EN_DISABLING` status bit; polling it hangs forever.

### LEDs: shutting TIMER0 down

The LEDs only light while PC07 toggles (1–10 kHz; the firmware uses 5 kHz from `TIMER0` CC0).

**FG22 quirk:** after `TIMER0->CMD = TIMER_CMD_STOP`, wait until `TIMER0->STATUS` shows neither
`RUNNING` nor `SYNCBUSY` before writing `TIMER0->EN = 0`, or the core takes a BusFault:

```c
TIMER0->CMD = TIMER_CMD_STOP;
while (TIMER0->STATUS & (TIMER_STATUS_RUNNING | TIMER_STATUS_SYNCBUSY))
    ;
GPIO_TIMERROUTE(0)->ROUTEEN = 0u;
TIMER0->EN = 0u;
```

The vector table sends every fault to an endless loop, so a BusFault looks like a hang.

### Switched supplies: do not back-feed

The panel (PC06) and flash (PA06) sit behind P-MOSFETs, the NFC chip behind PC05. A pin left high into
an unpowered chip feeds it through its protection diodes, so it is not really off. Keep this order:

1. Disable the peripheral and clear its `ROUTEEN`.
2. Set the bus pins low or disabled.
3. Switch the supply off (PC06 / PA06 high, PC05 released).

`epd_power_off()`, `spiflash_close()` and `nfc_close()` do this. `hal_init()` parks PC06 and PA06 high
(off) at boot.

### NFC: NTAG I2C

`I2C0` at 7-bit address `0x55`, about 90 kHz. Power PC05 and wait 10–12 ms first. Reading is two
transfers, with a **STOP** between writing the block number and reading the 16 bytes.
Our chip's capability container reads `E1 10 6D 0F`.

| Blocks | Use |
|---|---|
| `0x00` | UID, lock bytes, capability container; byte 0 sets the I2C address. **Never write.** |
| `0x01`–`0x0B` | free user memory: the only blocks `nfc_write_block()` accepts |
| `0x0C`–`0x0E` | Imagotag provisioning data. **Never write.** |

### SPI flash

W25Q80 on `USART1`, SPI mode 0, MSB first, 4.8 MHz. JEDEC id `EF 40 14`. The driver covers read
(`0x03`), 4 KB sector erase (`0x20`) and page program (`0x02`, up to 256 bytes inside one page), and
wakes the chip from deep power-down (`0xAB`) on open.

#### Layout

Defined in [`efr32_ota.h`](../ShelfKit-Firmware/platform/efr32xg22/ota/efr32_ota.h) and
[`idrec.h`](../ShelfKit-Firmware/jupiter/ganymede/include/idrec.h). This is not Europa's layout
([tag-identity.md](tag-identity.md)).

| Address | Contents |
|---|---|
| `0x000000`-`0x000FFF` | OTA staging header `GOTA` (magic, length, CRC-32, board ID, header CRC), written last |
| `0x001000`-`0x03FFFF` | staged application image |
| `0x0FF000`-`0x0FFFFF` | identity record `SKID`: node id, poll interval, checksum |

The `SKID` record survives resets, SWD flashing and OTA (bench: node `6C87` and a 60 s poll interval).
Without a valid record the node id is derived from the EUI-64. `SM_OP_SET_ID` and `SM_OP_SET_POLL`
rewrite it; `SM_OP_WIPE` erases it.

## Display: E2741QS0B3

### Pixel format

480 × 800 native (800 × 480 landscape), one plane, 2 bits per pixel, MSB first: the leftmost pixel of a
byte is in bits 7:6. A row is 120 bytes, a frame 96,000 bytes.

| Value | Colour |
|---|---|
| `00` | black |
| `01` | white |
| `10` | yellow |
| `11` | red |

### Bus

3-wire SPI: one data line (PC00) in both directions. Commands are sent with D/C low, data with D/C
high. Writes use `USART0` at 4.8 MHz; the OTP read is bit-banged, because SDA turns around, with nCS
framing every byte.

### Sequence

1. **Power on:** control pins as outputs, PC06 low, wait 20 ms.
2. **Reset:** wait 10 ms, nRST low 20 ms, high, wait 10 ms, wait for BUSY high. BUSY glitches for about
   1 ms after reset, so do not sample it at once.
3. **Read the OTP** (once per boot, then cached):
   - `0x70`, read 2 bytes: chip id `0x0D04`.
   - `0x90`, then `0xA2` with data `00 15 00 00 E0`; wait for BUSY.
   - `0x92`, read one dummy byte.
   - Bank 0 is valid if the next byte is `0xA5`. Otherwise skip to offset `0x70` (bank 1), which must
     start with `0xA5`.
   - Read 112 bytes in total from that bank's start.
   - Reset again (nRST low 40 ms).
4. **Initialise** from the OTP bytes (table below).
5. **Data:** command `0x10`, then 96,000 bytes, row 0 first.
6. **DC/DC on:** `0x04`, wait for BUSY (52 ms).
7. **Refresh:** `0x12 00`, wait for BUSY (20.1 s). There is no partial refresh.
8. **DC/DC off:** `0x02 00`, wait for BUSY; `0x00 07 2B 01`; `0xFF A5`; wait 400 ms; `0xEE A0 1E`;
   wait 4 ms; `0xEE 00 00`; wait 3 ms; `0xFF E3`; wait 6 ms.
9. **Power off:** nRST, nCS, D/C, SDA and SCK low for 200 ms, PC06 high, then disable the pins.

Skipping step 8 or 9 after a failed step leaves high voltage on the panel; the driver runs both even
when a BUSY wait times out.

The panel values differ per panel: **read them from OTP, never hard-code them.** The replay, in order
(`[a..b]` = OTP bytes):

| Command | Data | Command | Data |
|---|---|---|---|
| `0xE6` | temperature, °C | `0x50` | `[39]` |
| `0xE0` | `02` | `0x60` | `[40..41]` |
| `0xA5` | none, then wait BUSY | `0xE3` | `[42]` |
| `0x01` | `[16]` | `0xFF` | `A5` |
| `0x00` | `[26..27]` | `0xEF` | `[43..50]` |
| `0x61` | `[19..22]` | `0xDC` | `[59]` |
| `0x00` | `[17..18]` | `0xDD` | `[60]` |
| `0x06` | `[23..25]` | `0xDE` | `[61]` |
| `0x03` | `[30..32]` | `0xE8` | `[62]` |
| `0xE7` | `[33]` | `0xDA` | `[63]` |
| `0x65` | `[34..37]` | `0xFF` | `E3` |
| `0x30` | `[38]` | `0xE9` | `01` |

Read the left two columns top to bottom, then the right two.

Measured on our panel: chip id `0x0D04`, bank 0, `TRES` (`[19..22]`) = `01 E0 03 20` = 480 × 800.

### Driver API

[`include/epd_bwry.h`](../ShelfKit-Firmware/jupiter/ganymede/include/epd_bwry.h):

- `epd_probe_otp()`: power, read id and OTP, power off. No refresh.
- `epd_refresh_stream(gen_row, temp_c, &info)`: asks a callback for each of the 800 rows, so there is
  no framebuffer. Blocks for the whole refresh.
- `epd_draw_test_pattern()`: border, four colour bands and a checker strip.

## Image transfer (ShelfLink)

The server preset is `vusion-7.4-bwry` (encoding `bwry`, board `0x13`) in
[`displays.py`](../ShelfKit-Server/shelfkit/displays.py). It composes 800 x 480 and sends the panel's
native 480 x 800 scan. There are two paths, both ending in `END`:

```
BEGIN   [01]
ZCHUNK  [0B] [plane 0] [offset lo] [offset hi] [1..28 bytes of ECO file]
ZEND    [0C] [plane 0] [length lo] [length hi]
CHUNK   [02] [plane]   [offset lo] [offset hi] [1..28 bytes of 2bpp data]
END     [03]
```

### Compressed (normal path)

One multi-colour ECO file on plane 0: the chain coding of Kim, Kim & Cho
([paper](ECO-ESL-ImageCompression.pdf), Figure 6) with `ColorPaletteSize = N`, `N = 1..7`. White is the
implicit background, so up to 8-colour panels fit; the palette order is black, red, yellow, blue,
green, orange, magenta. Ganymede uses `N = 3`. With `N = 1` the file is bit-for-bit Europa's per-plane
format. Encoder: [`eco.py`](../ShelfKit-Server/shelfkit/eco.py); decoder:
[`eco_rx.c`](../ShelfKit-Firmware/jupiter/ganymede/src/eco_rx.c).

The tag collects the file in a 16 KB RAM pool (`ECO_POOL_SIZE`) and, after `END`, decodes it straight
into the panel in bands of 16 rows (960 B + 1,920 B of buffers, whatever `N` is).

Bench, over Juno-1: an 800 x 480 4-colour service label went from 96,000 B to about 6.3 KB (~15x),
224 frames in 4.39 s, then a 20.1 s refresh (`img=1/201` in the hub log).

### Uncompressed (fallback)

Used only when the ECO file would exceed 16 KB (dithered photos). The frame goes as two 48,000-byte
halves; here the "planes" are **not** colour planes.

| Plane value | Native rows | Bytes |
|---|---|---|
| `0` | 0-399 | 48,000 |
| `1` | 400-799 | 48,000 |

Offsets restart at 0 for each plane and must arrive in order. The tag keeps no framebuffer: the first
`CHUNK` powers up the panel, each chunk goes straight to it, and `END` refreshes only if both halves are
complete. A frame is 3,430 chunks.

A transfer (either path, or an OTA) that stalls for 20 s is aborted.

## Radio link to Juno

The radio is Silicon Labs RAIL:
[`rf_rail.c`](../ShelfKit-Firmware/jupiter/ganymede/src/rf_rail.c). The hub is
[`probes/juno`](../ShelfKit-Firmware/probes/juno/README.md) (CC2531 USB stick).

| | |
|---|---|
| PHY | IEEE 802.15.4 2.4 GHz O-QPSK, 250 kbit/s (`RAIL_IEEE802154_Config2p4GHzRadio`) |
| Channel | 25 (2475 MHz) |
| PAN | `0x5300 \| net`: `0x535A` for net `0x5A` |
| Addresses | 16-bit; destination and source are ShelfLink node ids (hub `0x0001`, tags from `0x0100`) |
| ACKs | no 802.15.4 ACKs; ShelfLink acknowledges and retries |
| Power amplifier | HP PA, 1.8 V |

```
PHR | 41 88 | seq | PAN lo hi | dst lo hi | src lo hi | ShelfLink frame | FCS
```

`41 88` is FCF `0x8841`, little endian: data frame, PAN id compression, short addresses. FCS is the
hardware CRC-16. RAIL runs promiscuous with auto-ACK off; the tag filters PAN and destination in
software. The ShelfLink state machine and the hub's host protocol are in
[wireless-link.md](wireless-link.md).

The tag polls every 120 s by default (15 s while the hub has data, backing off to 480 s after missed
polls: 15 s doubled five times, so the 600 s ceiling is never reached). The 24-byte poll carries `SM_POLL_BOARD` = `0x13`, firmware version, supply sag, temperature and
an energy estimate; it is sent after a reset, after an image refresh and hourly.
It also says what became of the last picture (`img=<result>/<tenths of a second>` in the hub log):

| Result | Meaning |
|---|---|
| 0 | the panel never went busy: nothing was drawn |
| 1 | shown |
| 2 | the panel did not finish in time |
| 3 | refused: made for another panel size (from 1.1.1-72) |
| 4 | did not arrive in one piece (from 1.1.1-72) |

Firmware before 1.1.1-72 reports 0 for the last two as well. The codes are `SM_IMG_ST_*` in `shelfmsg.h`.

### Bench link

Hub: Juno-1 (IEEE `00:12:4B:00:1C:D4:A8:B5`, banner `radio=cc2531 ch=25`), running `fw=1.1.0-56`.

- `rssi=-61 dBm` (tag to hub), `hubrssi=-60 dBm` (hub to tag).
- First attempt, no retries, over more than 30 consecutive check-ins.
- On the bench Windows PC, COM3 clashes with a Bluetooth serial port: reassign Juno in Device
  Manager to a free COM number, or open it directly via its USB device interface path
  (`\\?\USB#VID_0451&PID_16A8#00124B001CD4A8B5#{86e0d1e0-8089-11d0-9ce4-08003e301f73}`).
- Juno-1 runs `1.1.1-71` since 2026-12-15 and logs ` board=13` on extended polls. If the server missed
  that poll, it takes the tag as a Ganymede because Juno hears it ([fleet](fleet/README.md#board-ids)).

### RAIL in the build

- `platform/efr32xg22/rail/`: `librail_efr32xg22_gcc_release.a` and headers from Gecko SDK v4.4.1.
- [`rail_shim.c`](../ShelfKit-Firmware/jupiter/ganymede/src/rail_shim.c): the 9 emlib/core symbols the library
  needs. `SYSTEM_ChipRevisionGet()` must set `CMU_CLKEN0_SYSCFG` before it reads `SYSCFG_CHIPREV`.
- [`startup.c`](../ShelfKit-Firmware/jupiter/ganymede/src/startup.c): the 13 RAIL interrupt vectors.

## Sleep and battery

The default build (`GANYMEDE_EM1_SLEEP=0`) sleeps in EM2 between polls:

1. Radio off: `RAIL_Idle(..., RAIL_IDLE_FORCE_SHUTDOWN_CLEAR_FLAGS, true)`.
2. Switched rails off: EPD (PC06 high), flash (PA06 high), NFC (PC05 released), LED pump off with
   `TIMER0` gated, `IADC0` gated.
3. SYSCLK and `EM01GRPACLK` to FSRCO, clear `HFXO_CTRL_FORCEEN` so HFXO stops, then `WFI`.
4. BURTC (LFRCO, 1024 Hz) wakes the core; HFXO and the radio come back.

Bench: consecutive 60 s sleep/wake cycles, each answered first try (`att=1`, `rssi=-61 dBm`).

The tag reports `avg_ua`, `life_days` and `vdd_sag`. Supply sag is measured; current and life are a
**model** in `main.c` (2 uA asleep, 6 mA awake, 500 mAs per refresh, 2,400 mAh for 4 × CR2450), not a
bench measurement yet.

## OTA and bootloader

| Internal flash | Size | Contents |
|---|---|---|
| `0x00000000`-`0x00003FFF` | 16 KB (2 x 8 KB pages) | [bootloader](../ShelfKit-Firmware/platform/efr32xg22/bootloader/src/main.c), 1,356 B |
| `0x00004000`-`0x0003FFFF` | 240 KB (30 pages) | application, about 54.7 KB with RAIL, ECO and the boot screen |

The application receives the image ([`fw_rx.c`](../ShelfKit-Firmware/jupiter/ganymede/src/fw_rx.c)) into the SPI
flash ([layout](#layout)):

| Message | Payload |
|---|---|
| `SM_OP_FW_BEGIN24` (21) | 24-bit length, IEEE CRC-32 |
| `SM_OP_FW_CHUNK24` (22) | 24-bit offset, up to 27 bytes |
| `SM_OP_FW_END` (6) | none |

`END` checks length, CRC-32, the `SKBD` marker for board `0x13` and the Cortex-M vectors, writes the
`GOTA` header and resets. The bootloader checks the staged image again, erases and programs internal
flash with RAM-resident MSC routines, verifies the CRC-32, erases `GOTA`, sets `VTOR = 0x4000` and jumps
to the application. An interrupted copy is retried at the next reset, because the header is still there.
There is no rollback: an image that passes the checks but does not run needs SWD.

Bench, over Juno-1: `1.1.0-69` to `1.1.1-69`, 54,696 B in 2,028 frames (~16 s); the tag checked in again
reporting `fw=1.1.1-69`.

## Service label

The server's label ([`service_image.py`](../ShelfKit-Server/shelfkit/service_image.py)) is a 1-bit
layout in four sizes (classes L, M, S, XS) showing the brand's planet with the model's moon in orbit.
The tag draws a matching screen of its own at power-on
([`svc.c`](../ShelfKit-Firmware/jupiter/ganymede/src/svc.c)).

## Build and test

Needs the Arm GNU Toolchain (`winget install Arm.GnuArmEmbeddedToolchain`). From the repo root:

```
python ShelfKit-Firmware/tooling/build-all.py --targets ganymede,ganymede-boot
```

| File in `Release/` | For |
|---|---|
| `shelfkit-ganymede-full-latest.hex` | first flash over SWD (bootloader + application) |
| `shelfkit-ganymede-latest.hex` | application only, at `0x4000`: OTA |

Options:

- `--define GANYMEDE_EM1_SLEEP=1`: sleep in EM1, so SWD attaches at any time (bench debugging).
- `--define SHELF_SERVICE_SCREEN=0`: skip the 20 s service screen at power-on.
- `--no-record`: compile check only; do not flash the result.

At power-on one LED lights for 0.2 s (**green**: radio initialised, **red**: it failed), then the
service screen is drawn and the tag starts polling.

### Diagnostics over SWD

Results are in `ganymede_diag` (68 bytes). Take its address from the `.map` (it moves between builds):

```
pyocd commander --pack <pack> -t efr32fg22c121f256gm40 -f 1000000 \
    -O adi.v5.max_invalid_ap_count=0 -c "read8 <address> 68"
```

| Offset | Field | Expected |
|---|---|---|
| 0 | `magic` (u32) | `0x534B4447` |
| 4 | `step` (u32) | 6 = running; lower = where it stopped |
| 8 | `sysclk_hz` (u32) | 38,400,000 |
| 12 | `hfxo_ok` | 1 |
| 13 | `radio_err` | 0 |
| 14 | `temp_dc` (i16) | die temperature, 0.1 C |
| 16 | `vdd_mv` (u16) | ~3300 |
| 18 | `node_id` (u16) | the node id |
| 20 | `flash_jedec[3]` | `EF 40 14` |
| 23 | `nfc_ok` | 1 |
| 24 | `nfc_uid[7]` | starts `04 AD B9` (our unit) |
| 32 | `epd.chip_id` (u16) | `0x0D04` |
| 34 | `epd.otp_bank` | 0 |
| 35 | `epd.otp_valid` | 1 |
| 36 | `epd.tres[4]` | `01 E0 03 20` |
| 40 | `epd.pon_ms` (u32) | ~52 |
| 44 | `epd.refresh_ms` (u32) | ~20,100 |
| 48 | `epd.refresh_ok` | 1 |
| 52 | `polls_sent` (u32) | counts up |
| 56 | `polls_ok` (u32) | follows `polls_sent` |
| 60 | `data_rx` (u32) | DATA frames received |
| 64 | `last_rssi` (i8) | about -60 on the bench |
| 65 | `last_attempts` | 1 |
| 66 | `phase` | 0 poll, 1 wait, 2 listen, 3 sleep |

The `_ms` fields count 1 ms polls, not a timer. Multi-byte values are little endian.

## Open items & future improvements

- **Power & battery measurement:** measure actual EM2 sleep current, active/RX/TX draw, and refresh
  energy on battery power (SWD unplugged, via Hubble or a uA meter) and calibrate the `main.c` model.
- **Hardware DCDC buck & LFXO:** verify whether the board's DCDC inductor and 32.768 kHz crystal
  (PD00/PD01) are populated. DCDC cuts active and radio current by about 35–40%, but **confirm the
  inductor first**: switching it on without one may brown the chip out at every boot, which only SWD
  can undo. The crystal only improves the clock's accuracy; it saves nothing worth having in sleep.
- **Battery life:** [ganymede-power-analysis.md](ganymede-power-analysis.md) has the estimate, the
  changes worth making and what to measure first. None of them is built yet.
- **NFC field-detect wake:** identify the NTAG `FD` pin (likely `PA03` or `PA08`) and wire EM2 GPIO
  wake so a phone tap triggers an immediate check-in (matching Europa's `@app.on_tap` experience).
- **Large frames & windowed transfers:** upgrade Juno (`probes/juno`) + Ganymede (`sl_efr32.c`) to
  larger 802.15.4 payloads (up to ~100 B per frame vs 32 B) and windowed ACKs (`SL_T_WDATA`), cutting
  55 KB OTA time from ~16 s to ~4 s and making uncompressed dithered photos ~3.5× faster.
- **Bootloader safety & diagnostics:** add a two-boot rollback / confirmed-boot flag or SWD-free
  recovery trigger, and bench-verify the uncompressed image fallback, NFC write, flash dump, and wipe.
