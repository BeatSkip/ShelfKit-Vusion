# Ganymede battery life: estimate and possible savings

**This is a calculation, not a measurement (2026-12-17).** No current has been measured on this board.
The inputs are the EFR32FG22 datasheet, times measured on the bench, and assumptions, marked below.
Nothing in "What to change" is built yet.

## Result

Four CR2450 cells, 2108 mAh usable, DC-DC converter off as today. The range in brackets goes from the
worst to the best case of every assumption.

| Use | Today | With the safe software changes | With everything, DC-DC included |
|---|---|---|---|
| No updates, polling every 120 s | 4.3 µA, 36 years (8.5–67) | 3.3 µA, 42 years | 2.3 µA, 51 years |
| 1 picture a day | 11.0 µA, **18 years** (5.7–38) | 9.4 µA, **20 years** | 8.2 µA, 23 years |
| 5 pictures a day | 38 µA, **6.0 years** (2.5–14) | 34 µA, **6.6 years** | 32 µA, 7.0 years |
| 24 pictures a day | 166 µA, **1.4 years** (0.7–3.4) | 151 µA, **1.6 years** | 144 µA, 1.6 years |
| Hub switched off or out of range | 9.0 µA, 21 years (6.8–31) | 3.5 µA | 2.3 µA |

Beyond about ten years the cells age before they are empty, so read those figures as "not the limit".

One picture costs about 583 mC (272–912). The panel's own refresh is about 500 mC of that, and firmware
cannot lower it. **Fewer refreshes is the only large saving**; everything else together adds about 10%.

## What to change

| | Change | Saves |
|---|---|---|
| B1 | Set `EMU_CTRL.EM23VSCALE`, so the chip sleeps at 0.9 V instead of 1.1 V. Nothing in the firmware sets it. | about 1 µA, always (0.3–2.5) |
| B2 | No boot screen after a soft or brown-out reset. It also overwrites the label. | one refresh per reset |
| B3 | A shorter missed poll: fewer attempts, shorter timeout, radio off in between. | 4.5 µA while the hub is gone |
| B4 | Server: skip the 2 s wait after BEGIN, which only Europa needs. | 0.2 µA per daily picture |
| T1 | Sleep while the panel is busy. `wait_busy()` spins for 20 s now. | 0.4 µA per daily picture |
| T2 | Poll every 300 s instead of 120 s. | 0.2 µA, but changes arrive later |
| H1 | Switch the DC-DC converter on. | about 1.2 µA at one picture a day |

- "Safe software changes" above are B1–B4, T1 and sleeping the CPU while the radio listens.
- Do not shorten `SHELF_LISTEN_MS` below about 2.1 s before B4 is in: the tag would stop listening
  before the server starts sending.
- **H1 needs the inductor confirmed on the board first.** Without one the chip may brown out at every
  boot, and only SWD can undo that.
- A 32.768 kHz crystal saves nothing worth having in sleep.

## Faults matter more than tuning

| Fault | Pack empty in |
|---|---|
| Reset loop that redraws the boot screen each time | about 4 days |
| Hang with the radio on (`Default_Handler` loops forever, and there is no watchdog) | about 12 days |
| Hang with the radio off | about 53 days |
| Hub that always says there is data waiting | about 81 days |
| Bootloader left waiting after a failed copy | about 160 days |

A watchdog that stops during sleep, together with B2, closes the first three.

An unknown leak matters just as much. At one picture a day, 10 µA extra leaves 10 years, 100 µA leaves
2.1 years and 500 µA leaves half a year. Europa had about 500 µA nobody had explained. On Ganymede, PC05
(the NFC supply) floats and is the first suspect.

## Measure first

1. Sleep current, SWD unplugged: Hubble with a shunt of about 100 Ω and a capacitor across the tag.
2. One full refresh, with a 4.7 Ω shunt. This checks the largest assumption.
3. One poll with its listen window.
4. With a multimeter: is the DC-DC inductor there, and what does PC05 drive?

## Main assumptions

| Input | Likely value | Source |
|---|---|---|
| Sleep (EM2, LFRCO, all RAM, 0.9 V) | 1.95 µA, ×1.5 at 1.1 V | datasheet; the factor is assumed |
| Leakage of the rest of the board | 1 µA (0.3–10) | assumed |
| Radio listening, CPU spinning | 7.6 mA | datasheet |
| Panel during a refresh | 25 mA (10–40) for 20 s | current of a comparable 7.5" panel; time measured |
| Receiving a picture | 4.4 s | measured |
| Self-discharge | 1% a year | assumed |
