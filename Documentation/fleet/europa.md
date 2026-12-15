# Europa — SES-imagotag Vusion 2.6" BWR

| | |
|---|---|
| **Name** | Europa (Jupiter = SES-imagotag) |
| **Board ID** | `0x11` |
| **Kind** | tag |
| **Model** | Vusion 2.6" BWR shelf label, UU340 variant |
| **MCU** | Axsem/onsemi AX8052F143: 8051 core + AX5043 sub-GHz radio, 26 MHz; 256 B IRAM, 8 KB XRAM (~7 KB used), 59,389 B code (~41 KB used), ~150 B stack left |
| **Radio** | AX5043, 868/869 MHz FSK, 100 kchip/s, 25 kHz deviation; radio profiles 0-6 ([radio-profiles.md](../radio-profiles.md)) |
| **Panel** | Good Display GDEW026Z39: 296×152, black/white/red, IL0373, SPI, OTP waveform; driven rotated (152 × 296) as two 5,624-byte planes |
| **Power** | 1× CR2450 |
| **Firmware** | `ShelfKit-Firmware/jupiter/europa` (build-all `europa`) + `platform/ax8052/bootloader` (`bootloader`) |
| **Release file** | `shelfkit-europa-full-latest.hex` (bootloader + application, first flash); `shelfkit-europa-latest.hex` (application only: serial bootloader or OTA) |
| **Flash with** | A blank board: the AXSDB debugger with the full image. After that: `axsem-flasher.py` over the serial bootloader (38400 8N1, BOOT pin on the adapter's DTR), or OTA from the server. Never send the full image through the serial bootloader. |
| **Talks to** | Galileo; Voyager's CC1101 port listens on profiles 3/4 |
| **Status** | **In service** (2026-12-14: 1.1.0-67/68, ~13–14 µA average, 300 s polls) |
| **Units** | Europa-3DEA, Europa-E1D6, Europa-5F6C, Europa-55FD |
| **Skill / deep docs** | `axsem-expert` skill; [signal-list.md](../signal-list.md) (pin map), [wireless-link.md](../wireless-link.md), [ota-update.md](../ota-update.md), [tag-identity.md](../tag-identity.md), [power-deepdive.md](../power-deepdive.md), [nfc-field-detect.md](../nfc-field-detect.md) |

The Galileo hub is the same board running `probes/galileo`.

## Hardware

- NFC: FM11NT081DS. SPI NOR flash (128 KiB class).
- Toolchain: SDCC 3.6.0 (`-mmcs51 --model-small`). The applications talk UART at 115200.

## Firmware behaviour

The tag polls the hub (network id 0x5A, hub node 0x0001) with reliable, retried frames:
every 2 min by default, 30 s while the hub has data, 5 min when idle, longer on a weak link.
Between polls it sleeps, with the radio in the AX5043's deep sleep and the MCU in Sleep.
The receiver closes right after a "nothing queued" reply, so the server pre-arms the hub
before a push. An image arrives in chunks (raw, or ECO-compressed planes) straight into the
panel controller, with no frame buffer in RAM; then comes a ~15 s full refresh and deep
sleep. The node id lives in SPI flash; OTA updates go through the bootloader.

## Gotchas

- PA5 (transistor U4) is the panel supply and is **active low**. Without it the panel accepts
  a frame and never refreshes.
- Panel reset shares PB5 with UART0 RX: enabling RX kills the reset line.
- Panel BUSY is **active low** on this board, and must be read as `PINB_2`, not `PORTB_2`
  (fixed in 1.1.0-68).
- LEDs PB0/PB7/PB6/PC4 (white/blue/green/red): pulse only, never hold them on.
- Internal RAM is full: buffers go in `__xdata`.
- SPI flash: sector 0 holds the OTA header, sector 1 the identity record, sector 2 is
  reserved, the image starts at sector 3. On first boot, with no identity that parses, the
  tag wipes sectors 0-3..11, so a used tag starts clean.
