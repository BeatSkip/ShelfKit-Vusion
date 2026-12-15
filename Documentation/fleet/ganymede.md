# Ganymede — SES-imagotag V300 7.4" BWRY

| | |
|---|---|
| **Name** | Ganymede (Jupiter = SES-imagotag) |
| **Board ID** | `0x13` |
| **Kind** | tag |
| **Model** | V300 7.4 BWRY GU140, FCC model EDG3-0740-A, PCB RFRTx026D |
| **MCU** | Silicon Labs EFR32FG22C121F256GM40 (Cortex-M33, 256 KB flash, 32 KB RAM), HFXO 38.4 MHz |
| **Radio** | EFR32 RAIL, IEEE 802.15.4 O-QPSK 250 kbit/s, ch 25 (2475 MHz), PAN 0x535A (`platform/cc25xx/shared/cc_rf/inc/cc_rf.h`) |
| **Panel** | Pervasive Displays E2741QS0B3, 7.4" black/white/red/yellow (Spectra 4), 24-pin FPC |
| **Power** | 4× CR2450 |
| **Firmware** | `ShelfKit-Firmware/jupiter/ganymede` (build-all `ganymede`) |
| **Release file** | `shelfkit-ganymede-latest.hex` |
| **Flash with** | SWD on the two back pads (SWCLK PA01, SWDIO PA02) + nRESET: J-Link / Simplicity Commander, or an RP2040/RP2350 running debugprobe. The first step is a mass-erase unlock, which removes the stock firmware for good. |
| **Talks to** | Juno |
| **Status** | Research only. `jupiter/ganymede` is a skeleton (no radio or panel driver, placeholder pins), now buildable with arm-none-eabi-gcc 14.2. No working SWD probe yet (2026-12-14). |
| **Units** | none flashed |
| **Skill / deep docs** | the notes below; `jupiter/ganymede` README |

## Research notes

Sources: the board photos in [photos/](../photos/) (IMG20261208202615 … IMG20261208204840) and
public reverse-engineering work on the same PCB (RFRTx026D):
- dovjonu's OpenEPaperLink port: <https://gist.github.com/dovjonu/eb298c18211ce074800050219e103dd5>
  (`rfrtx026d-oepl-wip.patch`: `oepl_efr32_hwtypes.c` pin map, `oepl_display_driver_pdbwry.c`)
- TenOfNine: <https://github.com/TenOfNine/imagotag-vusion-esl-reverse-engineering>
  (`docs/pinout.md`, `docs/panel-protocol.md`, `hardware/measurements.md`)
- georgestephanis (2.1" sibling, unlock tooling): <https://github.com/georgestephanis/hacking-imagotags>

Nothing here is measured on our own tags yet.

### Label and board

- Label: **V300 7.4 BWRY GU140**, ID `9900E713`, S/N `07M74S03308-P511543243`, made in Vietnam.
  FCC model **EDG3-0740-A** (FCC ID 2ACQM-EDG3-0740-A).
- PCB **RFRTx026D** (imagotag), L-shaped, 2 layers, 4× CR2450.
- Not to be confused with the E300 / `EDB2-*` tags (Qualcomm QCC710, BLE).

### MCU

**EFR32FG22C121**, marking `FG22 C121GG CD2G5G 2527` (ours: week 27 of 2025). QFN40, 26 GPIOs.
The marking does not tell the flash size: RFRTx026D units read back **256 KB**
(`EFR32FG22C121F256GM40`, DEVINFO MSIZE 0x00200100), a 2.1" tag with the same marking has
512 KB. Read `DEVINFO->MSIZE` after the unlock. RAM 32 KB.

- HFXO 38.4 MHz, LFXO 32.768 kHz (PD00/PD01; the OEPL port uses LFRCO instead).
- **Debug-locked** from the factory, device erase enabled, secure boot off: a DCI mass erase
  unlocks it (Simplicity Commander, `reflash.py -u` from OEPL, or `dci.py erase`). This
  **erases the stock firmware** for good; the UserData page survives.
- While locked, the stock firmware drops into EM4 fast: only the first SWD attempt after
  power-up answers. After the unlock, reset by power cycle or nRESET.
- SWD: **SWCLK PA01** (pin 22), **SWDIO PA02** (pin 23): the two small test pads on the back,
  just below the LEDs. **nRESET** (pin 11) has no pad: a via/trace left of the SWD pads.
  The four open vias are battery contacts. Marked on our board in
  [photos/v300-swd-pads.png](../photos/v300-swd-pads.png) (positions transferred from TenOfNine's
  `pcb-bottom-swd-pads-22-23.webp` and dovjonu's `rfrtx026d_swd_wiring.jpg`; nRESET approximate).
- Probe: a Raspberry Pi Pico with the `debugprobe` firmware (CMSIS-DAP) works; dovjonu used
  GP2 SWCLK, GP3 SWDIO, GP1 nRESET, 3V3 + GND on the battery contacts. Simplicity Commander
  needs a J-Link, so with a Pico use pyOCD (DCI unlock: georgestephanis `scripts/dci.py erase`).

### Pins (from the OEPL port, bench-verified there)

| GPIO | function | notes |
|---|---|---|
| PC00 | EPD SDA | USART0, bidirectional (3-wire reads of the panel OTP) |
| PC01 | EPD SCK | USART0 |
| PC02 | EPD CS | active low, single controller |
| PC03 | EPD D/C | low = command |
| PC04 | EPD RST | active low |
| PC06 | EPD power | P-MOSFET gate, **low = on** |
| PA07 | EPD BUSY | **high = ready** |
| PC05 | NFC power | high = on, 10 ms warm-up |
| PD02 / PD03 | NFC I2C SDA / SCL | NXP NTAG I2C at 0x55 |
| PB00 / PA00 / PA04 / PA05 | flash MOSI / SCK / MISO / CS | USART1, 1 MB SPI NOR (Winbond W25Q80, GigaDevice, ...) |
| PA06 | flash power | **low = on** |
| PB01 / PB02 / PB03 / PB04 | LED green / red / blue / white | active high |
| PC07 | LED charge pump | must toggle at 1–10 kHz (TIMER0 PWM) while an LED is lit |
| PA01 / PA02 | SWCLK / SWDIO | |
| PA03, PA08 | unknown | NFC field detect maybe |

No buttons. Battery voltage via IADC0 on AVDD (no pin).

### Panel

Pervasive Displays 7.4" BWRY "Medium" (Spectra 4), **E2741QS0B3**, 24-pin FPC.
- **480 × 800** native (800 × 480 landscape), one plane of 2 bits per pixel, MSB first:
  `00` black, `01` white, `10` yellow, `11` red. 96 000 bytes, command `0x10`.
- Waveforms in the controller's OTP; the per-panel register values must be **read from OTP**
  at every init (3-wire read: `0x70` → `0D 04` chip id, `0x90`, `0xA2 00 15 00 00 E0`, `0x92`,
  one dummy byte, 112 bytes; bank 0 if byte 0 is `0xA5`, else bank 1) and replayed.
- Update: `0xE6 temp` → `0xE0 02` → `0xA5` + BUSY → OTP register blocks → `0x10` + data →
  `0x04` PON + BUSY → `0x12 00` refresh + BUSY → DC/DC off sequence → power off (PC06 high).
  Full refresh **~22 s**, no partial mode. After RST, BUSY glitches high for ~1 ms; wait ~50 ms.
- Reference code: Pervasive's `Pervasive_BWRY_Medium.cpp` and app note "BWRY Medium update
  procedure", and `oepl_display_driver_pdbwry.c`.

### Radio and the ShelfKit hub

The stock firmware uses a proprietary, encrypted 2.4 GHz FSK protocol (11 channels of 1 MHz);
nothing about it is public. ShelfKit replaces it: the FG22 runs IEEE 802.15.4 O-QPSK through
RAIL (`RAIL_IEEE802154_Config2p4GHzRadio`), proven on this exact board by the OEPL port. The
hub is a CC2531 USB stick: [ShelfKit-Firmware/probes/juno](../../ShelfKit-Firmware/probes/juno/README.md)
(channel 25, PAN `0x535A`, plain 802.15.4 data frames carrying ShelfLink).

### To do

1. Solder SWD (+ nRESET, GND, 3 V) to a J-Link; `commander security status`; read DEVINFO.
2. Unlock (mass erase, irreversible), then bring-up: LED blink, panel OTP read, one refresh.
3. `jupiter/ganymede`: switch to the C121 (QFN40) and the right flash size; RAIL 802.15.4 driver;
   panel driver from the sequence above.
4. Server: a 800×480 BWRY display preset (the 4th colour, yellow, is new for ShelfKit).
