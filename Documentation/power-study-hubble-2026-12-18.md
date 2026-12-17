# Europa sleep floor: what firmware can and cannot change (2026-12-18)

Follow-up to [power-study-hubble-2026-12-15.md](power-study-hubble-2026-12-15.md). Tag `5F6C`
(Europa), **no battery**: only the two supply wires of the Hubble meter (INA219, 10 Ω shunt,
`COM14`) at 3.33 V, nothing else connected. Floors are the median current between check-ins,
raw (Hubble reads ~16 µA high).

## Result

**About 525 µA flows between check-ins that no firmware setting changes.** It is steady DC, with
no ripple and no periodic wakes, and it starts about 1 s after the radio parks. It acts like
~6.3 kΩ across the supply. Every state firmware can reach was tried; none lowered it. The cause is
most likely a part on the always-on supply (board hardware), not the MCU or the radio.

| State (battery saver on, `rail_off=1`) | Floor |
|---|---|
| fw 1.1.1-70 (release) | 566 µA |
| current source (has the PB1 fix in `pwr.c`) | **527 µA** |
| PA5 analog; `ANALOGA = 0xFF` (all of port A analog); PB/PC driven low | 527 |
| AX5043 pin functions 0x00/0x02; radio deep sleep vs POWERDOWN; radio SPI pins live | 527 |
| ADC channels, comparators, timers, UART0 off | 527 |
| pull-ups on PR6/PR7 while the radio sleeps (vendor default `PORTR = 0xCB`) | 527 |
| flash sent deep power-down (`0xB9`) at boot and before every rail cut | 527 |
| panel FPC unplugged (rail-held mode: 909 µA, unchanged from plugged) | no change |
| PA0/PA1, PB3/PB5, PC0-PC2 driven high | 594 |
| every pin a floating input | 1857 |

Rail held (NFC mode) adds ~334 µA on top: PA5 low against its ~10 kΩ pull-up.

## Why it is not the MCU or the radio

- `ax5043_off()` (`easyax5043.c:1004`) ends in POWERDOWN (~0.4 µA), so the older "MCU Standby +
  radio off = +280 µA" test compares MCU Standby with MCU Sleep (85 + 210 ≈ 293 µA by the
  datasheet). The MCU does reach Sleep, and the radio is bounded to ≲65 µA.
- Forcing every radio mode by hand changed nothing (table above).
- What still runs in Sleep (LPXOSC force-run, wtimer0, XRAM retention) adds up to ~3-4 µA.
  `LPXOSCGM = 0x90` (vs 0x8A in the vendor template) and full 8 KB `XRAMKEEP` are the only MCU-side
  items left untested, each worth a few µA at most.

## Vendor material checked

- `build/AX-RadioLAB` (template firmware and libmf): the low-power template sets
  `ANALOGA = 0x18`, pull-ups on unused inputs, `PORTR = 0xCB`, `LPXOSCGM = 0x8A`. Its libmf
  sources match `platform/ax8052/sdk/libmf` (differences only in UART and debug-link helpers).
- AND9675 (`Documentation/articles-app-notes-files-...-wireless-alarm-system.pdf`): sleep floor
  **90 µA**, and they needed an explicit `ax5043_enter_deepsleep()` to get there. Vendor code does
  not reach the datasheet's ~2 µA by itself.
- FM11NT081D (NFC) standby is 0-1 µA (35 µA with CSN active), so not the floor.

## Battery saver does not put the flash in deep power-down

In `rail_off` mode `extflash_power_down()` (`jupiter/europa/src/flash.c`) only cuts the rail.
The bench notes ([pa2-pa5-findings.md](pa2-pa5-findings.md)) show the flash still answering with
PA5 high, so it may not lose power. Sending `0xB9` anyway did not change the floor, so this is
correctness, not the 500 µA.

## Measurement notes

- The sweep in the uncommitted `SHELF_HUBBLE_SWEEP` block worked only after it stepped once per
  check-in (its 4 s wtimer steps never advanced). It is removed again; the version with the
  `LPXOSCGM`, `MISCCTRL` and `ADCTUNE2` writes was unsafe and was never flashed.
- The INA219 marker inputs read `pins=3` because they float; nothing is wired to them.
- The server's minimum check-in interval is 60 s.

## Next (hardware, not firmware)

1. Hold the MCU in reset (RESET pad to GND) and read the floor. Still ~525 µA means a board part.
2. Vary the supply (3.3 / 3.0 / 2.8 V). Proportional means a resistor or leaky part; a collapse
   below ~3.2 V means a protection diode.
3. Lift parts on the always-on supply one at a time (NFC VCC, flash VCC, U4, U5); look for a
   ~6.2-6.8 kΩ path from VDD to ground or to a pin.

## Small savings for later (reviews, not measured)

All need the floor fixed first to matter (total active budget ~5 µA at 300 s check-ins):
10 dBm TX when the hub's RSSI allows (~0.57 µA), 600 s night check-ins (server only, ~0.39 µA),
shorter `BEGIN_SETTLE_S` in the image path (~0.47 µA), `SHELF_PREAMBLE_BITS=64` (~0.18 µA, watch
`att=`), FEC off (~0.55 µA, hub and every tag together).
