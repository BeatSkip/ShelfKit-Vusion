# Future Plan: Integrated Hubble Power Study in Diagnostics Tab

Date: 2026-12-15  
Status: Planned (not implemented)  
Related hardware: **Hubble** (`telescopes/hubble`, CH552T + INA219, `VID_CAFE&PID_4013`, `10 Ω` default shunt = `1.0 µA/LSB`)  
Related docs: [power-study-2026-12.md](../power-study-2026-12.md), [power-audit-2026-12-12.md](../power-audit-2026-12-12.md), [fleet/hubble.md](../fleet/hubble.md)

## Goal

Add a first-class **Power Study** panel inside the ShelfKit-Server **Diagnostics** tab so any tag connected through the **Hubble** USB power meter can be profiled, compared across firmware builds / power modes (`rail=hold` vs `rail=off`, radio profiles, poll intervals, image refreshes), and archived directly from the web UI without running standalone scripts.

## Why

The 2026-12-15 Hubble bring-up on `5F6C` (`Europa`, `fw=1.1.1-70`) immediately proved why meter-driven studies belong in the UI:
- Software ammeter estimates (`avg=`) cannot see unmodelled board/rail sleep floors (e.g., `900 µA` `rail=hold` vs `557 µA` `rail=off` vs the `3 µA` constant in `shelf_config.h`).
- Coin-cell voltage slopes take days to weeks to separate builds; Hubble resolves sleep floor to `1.0 µA/LSB` in 8 seconds and captures full check-in / refresh waveforms at ~3 ms/sample.
- `ShelfKit-Server` already detects Hubble by its USB codename (`ShelfKit Hubble (INA219)`) via `win_ports.py` / `serial_link.py`, and already knows how to queue tag actions (`rail`, `interval`, `service`, `ota`) and store archived power runs in `shelfkit.db`.

## Proposed Architecture

### 1. Backend: Hubble Controller (`ShelfKit-Server/shelfkit/hubble.py`)
- Auto-detect Hubble port (`VID_CAFE&PID_4013` / product `"ShelfKit Hubble (INA219)"`), or allow manual port selection in the Diagnostics → Power Study card.
- Dedicated background reader thread (separate from hub panes so power sampling never competes with radio framing):
  - Probe (`I`), I2C check (`SCAN`), shunt configuration (`R <mohm>`, persisted in prefs, default `10000` mΩ), PGA (`G 0..3`), ADC mode (`N 0..15`), open-load zeroing (`TARE`), polarity auto-detect / sign-flip toggle (for swapped `VIN+`/`VIN-` leads).
  - Live snapshot stream (`1` or `S 50`) for a real-time µA / mV / mW readout badge while idle.
- **Automated Study Runner** (state machine coordinated with `app.py` tag events):
  - **Quick Sleep Floor** (10 s @ `G 0`, `N 15` 128× avg): reports mean, median, stdev, min/max, `vbus_mv`, and projected CR2450 life.
  - **Check-In Waveform** (`G 3`, `N 3`, `S 0`): arms on Hubble and waits for the selected tag's next check-in (correlated with hub `POLL` arrival timestamp), computes excess charge `Q_excess (µAs)`, active duration, peak/overflow flags, and phase breakdown (wake/FRC, radio settle, TX, RX wait, sleep).
  - **A/B Mode Comparison** (e.g., `rail=hold` vs `rail=off`, or before/after OTA):
    1. Temporarily drops tag poll interval to `60 s` (remembers original `poll_s` and restores it cleanly on finish or cancel).
    2. Captures sleep floor + 1–2 pure idle check-ins in Mode A.
    3. Queues mode switch (`rail=off` / `radio` / `ota`) and waits for tag confirmation in `POLL` flags.
    4. Captures sleep floor + 1–2 pure idle check-ins in Mode B.
    5. Restores original poll interval and saves the full study run.
  - **Refresh / Image Push Profile**: triggers a service-label push while Hubble streams, integrating total refresh energy (`mAs`), peak booster draw, and `vbus` sag.

### 2. Storage (`shelfkit/store.py`)
- New table `power_studies`:
  - `id`, `hex_id`, `started_at`, `finished_at`, `kind` (`sleep`, `poll`, `rail_ab`, `refresh`, `custom`), `fw`, `board`, `shunt_mohm`, `vbus_mv`, `summary_json` (sleep means/stdevs, poll excess `µAs`, projected life at 60/300/1800 s, delta between modes), `notes`.
- Optional compressed downsampled waveform blob (or `.csv.gz` under `ShelfKit-Server/data/power_studies/<id>/`) so historical waveforms can be re-plotted and exported as CSV.

### 3. HTTP & MCP API (`webapp.py`, `mcp_server.py`)
- `GET /api/hubble/status` — detected port, connection state, `I` config (`shunt_mohm`, `pga`, `adc`, `ofs_10uv`, `ina219`), live reading.
- `POST /api/hubble/connect` / `disconnect` / `config` (`shunt_mohm`, `invert_polarity`) / `tare`.
- `POST /api/hubble/study/start` — `{tag, kind, poll_s_override, restore_poll_s, modes}`
- `POST /api/hubble/study/cancel`
- `GET /api/hubble/study/status` — live progress step, live mini-waveform buffer, partial results.
- `GET /api/hubble/studies?tag=<hex>` & `GET /api/hubble/studies/<id>/csv` — history & CSV export.
- MCP tool `shelfkit_power_study` so agents can trigger/inspect Hubble studies directly.

### 4. Diagnostics Tab UI (`static/diag.js`, `static/index.html`)
- New sub-view or collapsible card in **Diagnostics**: **Power Study (Hubble)** alongside Fleet and Per-Tag views:
  - **Connection bar**: Hubble port dropdown (auto-selects `ShelfKit Hubble (INA219)`), shunt resistor selector (`1 Ω`, `4.7 Ω`, `10 Ω`, custom), `Tare (open load)` button, polarity flip toggle, live `µA / V` pill.
  - **Study launcher**: pick target tag (shows current `fw`, `rail_off`, `poll_s`), pick study preset (**Sleep Floor**, **Idle Poll**, **Rail Hold vs. Off A/B**, **Image Refresh**), Start / Cancel with live step indicator.
  - **Visuals**:
    - Side-by-side sleep floor bar comparison against 3–5 yr CR2450 target (`12–20 µA`).
    - Overlaid check-in current waveform (`mA` vs `ms`, zoomable, with `ovf` clip markers).
    - Battery life projection table across poll intervals (`60 s`, `300 s`, `1800 s`, `7200 s`) and daily refreshes (`0`, `1`, `2`, `5` /day).
  - **Saved Studies list**: compare past runs across firmware builds (e.g. `1.1.1-70` vs `1.1.1-72`), export CSV, or copy measured `SHELF_PWR_SLEEP_UA` straight into firmware config notes.

## Implementation Order
1. `hubble.py` serial controller + unit tests with a fake Hubble serial stream.
2. REST endpoints + `power_studies` SQLite table + CSV export.
3. Diagnostics tab UI card + waveform canvas + A/B comparison view.
4. Live bench verification on Europa (`5F6C`) and Ganymede (`6C87`).
