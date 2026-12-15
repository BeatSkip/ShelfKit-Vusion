# probes/voyager: ShelfKit hub on an RP2350 (CC2500 + CC1101)

> Fleet name: **Voyager**. Board card and which firmware goes where: [Documentation/fleet/voyager.md](../../../Documentation/fleet/voyager.md)

```
ShelfKit-Server (PC) --USB--> RP2350 --SPI0--> CC2500  2.4 GHz  CC2510 tags (SES-imagotag G1)
                                     --SPI1--> CC1101  868 MHz  Axsem tags (receive-only sniffer for now)
```

One USB device with **two serial ports**:

| Port | Interface name | What it is |
|---|---|---|
| first | `ShelfKit 2.4 GHz hub (CC2500)` | A full ShelfKit hub with the host protocol of `probes/galileo` and `probes/mariner` (`P V Q L G S B`, the same log lines). Add it in ShelfKit-Server as a hub pane, like any other hub. The banner says `chip=cc2500 ch=125 mcu=rp2350`. |
| second | `ShelfKit sub-GHz sniffer (CC1101)` | Receive only. It prints every AX5043 frame it can decode (`SNF ... POLL src=3dea ...`). This is the test of whether a CC1101 can replace the AX8052 hub. Open it in a terminal. |

On Windows both ports show up as "USB Serial Device (COMx)", in interface order.
The serial ports ignore the baud rate, except that opening one at **1200 baud** reboots
the RP2350 into its USB bootloader for flashing.

## Wiring (Pico 2; all pins in `include/hub_config.h`)

| Signal | CC2500 | CC1101 |
|---|---|---|
| SCK | GP2 | GP10 |
| MOSI (SI) | GP3 | GP11 |
| MISO (SO/GDO1) | GP4 | GP12 |
| CSn | GP5 | GP13 |
| GDO0 / GDO2 | GP6 / GP7 (optional) | GP14 / GP15 (optional) |
| VCC / GND | 3V3 OUT / GND | 3V3 OUT / GND |

Both chips are **3.3 V only**. The driver polls the chips over SPI, so GDO0 and GDO2 can
stay unconnected. A CC2500 module with a PA/LNA (e.g. "CC2500 + RFX2401C") needs its
switch pins driven from GDO0/GDO2: set `CC2500_IOCFG0`/`CC2500_IOCFG2` to the values in
its schematic. Debug `printf` goes to UART0 TX on GP0. The LED (GP25) flashes on every tag
poll, and blinks slowly when the CC2500 did not answer at boot.

## Build and flash

```
python ShelfKit-Firmware/tooling/build-all.py --targets voyager
```

The build needs the Pico SDK **2.x** (not the 1.5.1 in `C:\Program Files\Raspberry Pi`: it
cannot build for the RP2350) and picotool. On this PC they are in
`~/.pico-sdk/sdk/2.3.1` (`git clone -b 2.3.1 https://github.com/raspberrypi/pico-sdk` plus
`git submodule update --init lib/tinyusb`) and `~/.pico-sdk/picotool/2.3.1` (the
`picotool-*-x64-win.zip` from raspberrypi/pico-sdk-tools releases). The build also needs
CMake, Ninja and arm-none-eabi-gcc. The output is `Release/shelfkit-voyager-latest.uf2`.
To flash it, hold BOOTSEL while plugging the board in (or open a port at 1200 baud) and
copy the `.uf2` onto the `RP2350` drive.

## 2.4 GHz hub: the PHY

`src/cc2500.c` writes the register set of `platform/cc25xx/shared/cc_rf/cc_rf.c`: 26 MHz crystal,
2400 MHz + channel 125 x 199.95 kHz, 250 kBaud MSK, sync `D3 91`, whitening, CRC-16,
variable length, and on air `[dst lo][dst hi][net][ShelfLink frame]`. The CC2510 is a CC2500
core, so a G1 running `jupiter/io` and this hub share one PHY. **Change both files
together.** Values marked `check` came from SmartRF Studio presets and have not yet been
confirmed on hardware.

## Sub-GHz sniffer: what it tests

The AX5043 sends HDLC frames (bit stuffing, flags `7E`), bytes LSB first, with a CRC-16
(`platform/ax8052/shared/axradio/config.c`: `FRAMING 0x24`). The CC1101 has neither HDLC nor LSB-first
transmission. So `src/sniff.c` lets the CC1101 find the sync word, captures 60 raw bytes,
and does the rest in software: it removes the stuffed zeros, rebuilds the bytes, checks the
CRC and decodes the ShelfLink header. The decoder passes a host test with synthetic
AX5043 frames; it has not yet been tested on air.

- Use the uncoded **profile 3 or 4** on the Axsem hub (Settings → radio profile). Frames
  sent with the FEC profiles 0/1/2/5/6 cannot be decoded by a CC1101.
- Commands: `F<n>` profile, `Y<hhhh>` sync word (default `3355`), `M<0|1>` byte bit
  order, `R1` show frames that fail the CRC (with the raw bits), `S` counters, `V` settings.
- Nothing heard: try `R1` to see whether the sync word is found at all, then `Yccaa` with
  `M1` (the other bit order). If frames show up but the CRC fails, compare the raw bytes
  with the AX hub's log.
- Capture is streamed: the bytes are read out of the CC1101 while the frame arrives and
  the capture ends at the closing HDLC flag, up to 255 bytes, so the 128-byte windowed
  transfers fit too. After a frame the receiver is back hunting in ~0.1 ms (no calibration
  per packet; `SCAL` at start, after `F`/`Y` and every 5 minutes while quiet), so a hub
  reply right behind a tag frame is caught. `S` shows `ovf` (the main loop was away for
  more than the FIFO's 5 ms) and `long` (no closing flag within 255 bytes / 25 ms).

Once the sniffer decodes the fleet reliably, the next step is transmitting: the same
framing in reverse, then a second `struct hub` on port 1.

## Not verified on hardware yet

Built, not run. First checks: both COM ports appear; the first prints the hub banner and
`radio ok, listening`, otherwise `radio init failed` (check the CC2500 wiring and 3.3 V);
`V` on the second port prints the CC1101 version and profile.
