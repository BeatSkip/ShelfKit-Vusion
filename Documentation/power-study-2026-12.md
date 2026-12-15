# Power study, December 2026: build 1.1.0-56 and the comparison builds

The goal is the manufacturer's figure: 3–5 years on one CR2450 with a daily refresh. With
527 mAh usable, that is an average of **about 20 µA for 3 years or 12 µA for 5 years**
(1 µA continuous = 8.76 mAh/year). Every figure below marked "est." is a datasheet and code
estimate from `Documentation/power-audit-2026-12-12.md`, not a measurement.

## What 1.1.0-56 changes (2026-12-13)

| # | Change | Where | Expected saving (est.) |
|---|---|---|---|
| P1a | SPI flash into deep power-down (`0xB9`) while the rail is held; released (`0xAB`) before an OTA reset | `jupiter/europa/src/flash.c`, `fw_rx.c` | 20–25 µA |
| P1b | Panel (IL0373) into deep sleep at boot instead of standby until the first image | `jupiter/europa/src/epd.c` `epd_boot_sleep()`, `main.c` | ~33 µA until the first image |
| P2 | After a Sleep wake, the FRC tuning the last calibration reached is written back and topped up with 8 updates instead of a 128-update calibration from scratch (~125 ms in Standby on every wake, ~75 wakes per panel refresh). Switch: `SHELF_FRC_FAST_RESUME` (1), `SHELF_FRC_RESUME_UPDATES` (8) | `platform/ax8052/shared/shelfhw/shelfhw.c` | 0.5–1.5 µA + ~4 mAs per image |
| P4 | Tag log muted by default (`SHELF_LOG_MUTE 1`, as the comments always said), and the 8-register radio snapshot after every radio wake is only compiled into log builds | `jupiter/europa/include/shelf_config.h`, `main.c` | ~0.5 µA (1.15 µA at 120 s polls) |
| P8 | Server: no pre-arm (`Q<addr>`) at the start of a push. Every push starts from the tag's poll, whose reply was already flagged; the extra Q armed the *next* poll, so after every push the tag was told "data follows" with nothing queued, held its receiver for the whole 2 s window and stayed in 30 s burst polling. Failed frames and deferred jobs still re-arm | `ShelfKit-Server/shelfkit/app.py` `_send_worker` | ~0.55 µA (2.7 µA at 10 images/day) |
| P10 (part) | The tag no longer links the hub's 2 KB serial receive ring (`SHELFHW_HOST_RX_RING 16u`): XRAM 6999 → 4961 B | `shelfhw.c`, label `shelf_config.h` | none yet, see below |

Not changed:
- **P10's actual saving** (keep only one XRAM half in Sleep) needs `PCON.XRAMKEEP`. It also
  needs everything that must survive Sleep to fit in 4 KB, and the tag still uses 4961 B.
  libmf already sets those PCON bits itself. We don't write PCON from a running path.
- P3, P5, P6, P9, P11, P13 and P14 are still open. P1c is the subject of build C below.

To read a tag's log again: `build-all.py --targets jupiter/europa --define SHELF_LOG_MUTE=0 --out Release/debug-log`.

Builds (see `ShelfKit-Firmware/build-log.md`):

| Build | File | What |
|---|---|---|
| 1.1.0-56 | `Release/shelfkit-europa-latest.hex` (+ hub, bootloader, full) | **A**: the new default |
| 1.1.0-57 | `Release/compare-56/B-short-preamble/shelfkit-europa-B-short-preamble.hex` | **B**: A + 64-bit transmit preamble |
| 1.1.0-58 | `Release/compare-56/C-rail-off/shelfkit-europa-C-rail-off.hex` | **C**: A + switched rail off between uses, no NFC tap |

Flash the tags with the **app-only** hex over serial (`tooling/axsem-flasher.py -p COMx`, or the
server's Flash page, serial bootloader). The hub doesn't need a reflash for any of the three: the
P8 fix is server-side, and B only changes what tags transmit.

## The comparison builds

> **Since 1.1.0-62, C is a run-time switch:** flash 62 on every tag and pick the mode per tag in
> the tag inspector (Power mode: NFC tap = A, Battery saver = C). The same tag can be measured in
> both modes. A tag in battery saver can't be woken by a tap, so a change back reaches it at its
> next check-in. B stays a separate build: a wrong preamble could cut a tag off from the hub, and
> then it couldn't be switched back over the air.

### A: 1.1.0-56, the new default
Everything in the table above. It is the reference for B and C.

### B: short preamble (radio format, hub-compatible)
The tag transmits a 64-bit preamble instead of 112 (`SHELF_PREAMBLE_BITS=64`). Receivers don't
change, so B tags talk to the unchanged hub. The hub's replies keep 112 bits.

With FEC on, everything on air, preamble included, is rate-½ coded at 100 kchip/s
(`config.c`: TXRATE 0x00FC10 = 100 kchip/s at 26 MHz, FEC 0x13). An idle poll is about
112 + 32 + 14×8 = 256 data bits = 512 chips ≈ **5.1 ms** of transmission (est.). The preamble
is 44 % of that. 112 → 64 bits saves ~0.96 ms × ~55 mA ≈ **53 µAs per tag frame** (est.):

- idle polls every 300 s: ~0.18 µA
- 2 images/day (~31 acknowledgements each): ~0.04 µA
- **total ~0.2 µA**, about 1 % of a 3-year budget.

The risk is that the hub's receiver doesn't acquire in time. That shows up as **failed polls and
higher attempt counts**, and a failed poll costs ~11× a good one (est.). B is worth keeping only
if its attempts and failed polls match A's.

### C: rail off between uses (P1c, the big unknown)
`SHELF_NFC_POLL=0`, `SHELF_NFC_RAIL_HOLD=0`. The switched rail (PA5/U4: panel, flash, NFC chip) is
cut whenever nothing uses it. This build also adds what an earlier rail-off attempt lacked:
before the rail goes off, every signal into those chips is driven **low**:
- panel D/C, CS and reset;
- flash CS, SCK and MOSI (SPI master off);
- NFC CS and field-detect;
- BUSY and MISO become inputs without pull-ups.

Left high, those signals back-power the chips (C7EC drew milliamps that way on 1.1.0-50).
`pwr_on()` deselects all chips the moment the rail comes back (`jupiter/europa/src/pwr.c`).

What it measures: the held-rail floor of A (flash in deep power-down + panel deep sleep +
NFC chip + the current through PA5's pull-up) against nothing. The audit puts P1c alone at
30–300 µA depending on the resistor; it may be the largest item left. The cost: **no NFC tap
wake** (the server's poll interval is the only way in), until PB3 gets a pull-up or the NFC
chip moves to the always-on rail (hardware).

What to watch: a C tag that stops polling, or that shows an image wrongly after a cold panel
start, means the rail cycle is broken. Reflash A over serial.

## How to run the comparison

**Tags:** at least one tag per build, better two. Keep one or two tags on **1.1.0-55** as the
control: they show what the old floor did on the same day, the same hub and the same weather.
Fit **fresh cells from the same pack** in every tag at the same time, and keep the tags at
similar distances from the hub. Leave the serial adapter disconnected (its DTR sits on PB3).

**Same workload for every tag:**
- Leave the poll interval at the default 300 s; don't change it per tag.
- Push the same image to every tag twice a day, for example with one InkApp or the same
  manual push at fixed times. A daily refresh is the target case.
- Tap nothing. C can't be tapped, so A, B and the control must not be tapped either.

**What to record, in order of value:**
1. **Current with a meter** (the only real answer, ~10 minutes per tag). Put a multimeter on
   its µA range, or a PPK2/µCurrent, in series with the cell. Put ≥470 µF across the tag's
   supply after the meter so the transmit peaks don't reset it. Read the floor between polls:
   - after boot and before any image (A: rail held, panel in deep sleep);
   - after one image;
   - for C, the same two.
   A against C answers P1c directly. Also measure the resistance from PA5 to VDD with the board
   unpowered (it decides P1c's size).
2. **Fleet diagnostics** (server → Diagnostics, fleet view; `/api/diag/fleet`): per tag and
   per firmware build, the voltage drain (mV/day), missed check-ins and push results. The builds
   report as 1.1.0-55/56/57/58, so the groups separate on their own.
   - The most important rows: missed check-ins (B and C), pushes that failed or needed a
     retry (all), and any boot/reset the hub log shows.
   - **Gap:** the attempts a poll needed (`att=` in the hub's `POLL` lines, the early sign of a
     preamble that is too short) are only in the hub log, not in the diagnostics. Save the
     log (Hubs → Save log) once a day, or have the server count `att=` per build.
3. **The tags' own estimate** (`avg=`/`life=` on a tapped or first poll). It is a model
   (state times × the currents in `shelf_config.h`), so it can't see a floor the firmware
   doesn't know about. Use it only to compare radio-on time between A and B.

**How long:** a CR2450's voltage is flat for most of its life. At 5–60 µA a cell loses 0.1–1.4 mAh
a day, too little to separate builds by voltage in less than 2–3 weeks. The meter readings
answer the current question in an evening. The 2–3 week run is there to catch failures
(polls lost, tags stuck, pushes failing), and those count for more than a fraction of a µA.

**Reading the result** (est., at 300 s polls and one or two refreshes a day):

| Item | A (held rail) | C (rail off) |
|---|---|---|
| Sleep floor: MCU + radio deep sleep | ~1.5–3 µA | ~1.5–3 µA |
| Rail floor: flash DPD 4.5 + panel deep sleep + NFC + PA5 pull-up | 5–300 µA (measure) | ~0 |
| Polls (300 s, ~700 µAs each) | ~2.3 µA | ~2.3 µA |
| Images (1–2/day) | ~1–2 µA | ~1–2 µA (+ rail ramp per image) |
| **Life on 527 mAh** | **depends on the rail floor** | **~6–9 years (est.)** |

If A's measured floor between polls is under ~10 µA, A meets 3–5 years and keeps the NFC tap.
If it is tens of µA, the choice is NFC tap or battery life, until the PB3 pull-up mod.

## What changes to the radio format can gain

The radio format is a small part of the budget. A tag spends ~5 ms transmitting and ~25–30 ms
listening per poll, against 300 s of sleep. Estimates per tag, 300 s polls, 15 dBm:

| Change | Breaks existing tags/hub? | Saving (est.) | Cost |
|---|---|---|---|
| Shorter tag preamble 112 → 64 (build B) | No | ~0.2 µA | Possibly more failed polls |
| Shorter preamble on the hub's replies too | No (hub reflash only) | +~0.03 µA | Same risk, on the tag's receiver |
| FEC off (rate ½ → uncoded) | **Yes**: hub and every tag together, regenerated `config.c` | ~0.5 µA (halves every frame) | ~3–5 dB less link margin (est.), so more failed polls at range |
| FEC off + short preamble | **Yes** | ~0.65 µA | As above |
| TX power 15 → 10 dBm (fixed) or adaptive from the hub's RSSI (P6) | No | ~0.4 µA (PA ~55 → ~30 mA, est.) | Range; adaptive falls back to 15 dBm on a retry |
| Poll interval 300 → 600 s (not a format change) | No (server setting) | ~1.2 µA | Pushes wait up to 10 min |
| Night poll stretch `L<hh>` (P13) | No (server) | 35–45 % of off-hours polls | Nothing at night is pushed quickly |

So the whole radio-format redesign (FEC + preamble) is worth **~0.65 µA**. That is ~3–5 % of the
3–5-year budget, but ~15–20 % of the ~3–4 µA a fully fixed tag could reach. It is worth doing
**last**, once the rail floor is known and fixed, and only together with a hub update.
Before then, TX power (P6) and the poll schedule (interval, P13 night stretch) give about the
same saving or more without breaking anything.

If you want to test FEC off later: it can't run beside the current fleet on one hub. It needs
a second hub (same board) built with a regenerated AX-RadioLAB `config.c` (FEC off, same
frequency or a second channel), and a second server instance (`--port 8081 --db <other.db>`)
for that hub. The tags under test are then flashed with the matching build. Compare its
failed-poll rate and the meter reading per poll against B.

## Next steps after the study

1. Decide the rail policy from A against C (and the PA5 pull-up value).
2. P3 (BUSY pull-up), P6 (adaptive TX power), P5 (XTAL wait instead of a 7 ms busy wait in
   FULLRX), P9 (image-receive path), P11 (failed-poll costs), P13 (night stretch on the server).
3. Radio format (FEC/preamble) last, with the hub.
