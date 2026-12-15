# Power audit, 2026-12-12 (Axsem tag + hub)

Read-only audit by Gemini Neon of `jupiter/europa`, `probes/galileo`, `platform/ax8052/shared`, `common/shelflink`
and the server push path, after builds 44–55. Nothing here is implemented yet; figures are
estimates from datasheets and code paths, not measurements. Spot-checked in code: P1a
(`extflash_power_down()` is a no-op with `SHELF_NFC_RAIL_HOLD 1`), P4 (`SHELF_LOG_MUTE 0`),
P2 (`SHELF_POLL_ARM_MAX_S 100`).

Assumptions: CR2450, 527 mAh usable (1 µA continuous = 8.76 mAh/year), 300 s idle polls,
2 image updates/day. A good idle poll is ~28 ms radio-on / ~700 µAs (~2.3 µA average); a
failed poll ~7.8 mAs (11× a good one).

## Already done (verified in code)

MCU Sleep (+ UART sleep fix, bootloader bypass), MCU XOSC off at boot, PA2 parked low, PA5
consistency in `panel_off()`, AX5043 deep sleep + immediate close on a quiet reply,
non-blocking panel refresh with the radio parked, deferred `log_stats()` / red LED, ECO
compression, hub `B` batching, adaptive polling.

## Findings, by expected saving

| # | Finding | Saving (avg) | Status | Protocol |
|---|---|---|---|---|
| P1a | SPI flash left in standby (~25 µA): send `0xB9` (DPD, 4.5 µA) or `0x79` (UDPD, 0.2 µA) in `extflash_power_down()` even with the rail held; check the bootloader/OTA path wakes it (`0xAB`) | 20–25 µA | confirmed | ok |
| P1b | Panel (IL0373) in power-on standby from boot until the first image (~35 µA): send deep sleep `0x07 0xA5` at boot | ~33 µA until 1st image | confirmed | ok |
| P1c | PA5 held low against its external pull-up while the rail is held: 30–300 µA depending on the resistor. Measure it; option: `SHELF_NFC_RAIL_HOLD 0` with all panel/flash/NFC pins driven low first (loses NFC field-detect wake unless hardware-modded) | 30–300 µA | measure R | ok |
| P3 | PB2 (EPD BUSY) internal pull-up (65 kΩ) left on: ~46 µA whenever BUSY is low (rail off, during refresh, maybe in panel deep sleep). Measure PB2 first | up to ~46 µA | code confirmed, level to measure | ok |
| P2 | `frc_calibrate()` waits 128 updates (125 ms, Standby + FRC) on every Sleep wake; 3 wakes per 300 s poll (`SHELF_POLL_ARM_MAX_S 100`, could be 120 at 512 Hz). During a refresh the 100 ms tick + 125 ms calibration makes ~75 back-to-back wakes. Save/restore `FRCOSCFREQ` instead; wake on PB2 change for refresh end | 0.5–1.5 µA + ~4 mAs/image | confirmed | ok |
| P9 | Image/OTA receive: `shelfhw_poll_awake()` keeps the CPU out of Standby for the whole transfer; `BEGIN_SETTLE_S` 2 s with FULLRX; `pwr_init()` glitches PA5 + 100 ms ramp; early `PON`; radio in FULLRX during `eco_decode()` (could POWERDOWN); 100 ms park delay after `IMG_END` | 1.3–2.8 µA (6.5–14 at 10/day); ~250 mAs per OTA | confirmed (PON deferral needs a test) | ok (red-plane skip would change it) |
| P8 | Server re-sends `Q<addr>` at the start of every push (`app.py` `_send_worker`), leaving a stale pre-arm: the tag's next poll gets cmd=01 with nothing queued and holds FULLRX for the full 2 s window. Remove it / add a hub un-arm; shorten `SHELF_LISTEN_WINDOW_S` | ~0.55 µA (2.7 at 10/day) | confirmed | ok |
| P10 | Label links the hub-only 2 KB `host_rx_buf`; with transient buffers in the upper half, retain only 4 KB XRAM in Sleep | 0.7 µA | confirmed | ok |
| P6 | TX always 15 dBm (54.6 mA): adapt with `last_hub_rssi` (10 or 6 dBm, back to 15 on retry); also less battery sag | 0.5–0.6 µA + cell life | confirmed | ok |
| P4 | `SHELF_LOG_MUTE 0` default, `axradio_dbg_snapshot()` log, `listen_timer = 1` tick, `log_uart_start()` on every wake: 6 ms of UART printing while FULLRX is on | 0.46 µA (1.15 at 120 s) | confirmed | ok |
| P5 | Radio wakes straight into FULLRX and busy-waits 7 ms before TX; wait for XTALREADY in XTAL_ON instead | 0.35 µA | confirmed (fragile path, soak test) | ok |
| P7 | Hub's own panel refresh blocks its radio ~15 s; `hub_display.py` `timeout_s=300` equals the tag poll interval, so tags flap and trigger redraws that make other tags' polls fail | 0.1–15 µA | confirmed | ok |
| P11 | Failed polls: 250 ms grace, 60 ms response timeout (hub RTT ~10–12 ms), FULLRX during backoff; hub drops a POLL_RSP (and the pre-arm) when busy in a batch | cuts failed polls ~65% | confirmed | ok |
| P12 | Rate-1/2 FEC + 112-bit preamble: dropping both halves air time | ~0.5 µA | confirmed | **breaks PHY** |
| P13 | Server never sends `L<hh>` (poll stretch) at night; post-image 30 s + 3×180 s cooldown even for one item; LPOSC vs LPXOSC; `LPXOSCGM` | 35–45 % of off-hours polls | confirmed | ok (`SM_CMD_MORE` would change it) |
| P14 | Boot: FULLRX on during 250 ms LED + 1 s first-poll delay; PA5 cycled 4×; no low-VDD throttle (end-of-life boot loops) | small, but stops EOL loops | confirmed | ok |

## Status (2026-12-13)

Implemented in 1.1.0-56 (details: `Documentation/power-study-2026-12.md`): **P1a, P1b, P2, P4,
P8** (server), and the buffer half of **P10**: the 2 KB ring is gone from the tag. The
XRAMKEEP half is not done, because the tag still uses 4961 B of XRAM and PCON isn't written
from running code. **P1c** is under test as comparison build C (1.1.0-58: rail off, pins parked
low). The short-preamble part of **P12** is build B (1.1.0-57, transmit-only, hub unchanged).

## Suggested order

1. Measure: idle board current before/after the first image, PA5-to-VDD resistance, PB2 level
   with the panel in deep sleep.
2. P1a + P1b + P3: the rail floor (tens of µA) dwarfs everything else.
3. P2, P4, P8, P10, P6, P9, P5: the remaining ~6–8 µA down to ~2–3 µA.
4. P12 only together with a hub + fleet update.
