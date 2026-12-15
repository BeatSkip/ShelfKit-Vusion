# ShelfKit Power Meter (WCH CH552T + TI INA219)

> Fleet name: **Hubble**. Board card and which firmware goes where: [Documentation/fleet/hubble.md](../../../Documentation/fleet/hubble.md)

Standalone USB power analyzer firmware for profiling ShelfKit tags (starting with the AX8052F143
Axsem labels) and other low-power MCU boards.

The CH552T enumerates as a standard USB CDC-ACM virtual COM port (no custom driver needed on
Windows 10/11, Linux, or macOS), polls the INA219 over bit-banged open-drain I2C, stamps every
sample with a microsecond-resolution monotonic clock, reads two high-impedance digital marker
inputs alongside the power trace, and integrates charge (µAs) and average/min/max current on-chip.

## Hardware wiring (CH552T TSSOP-20)

| CH552T pin | Port | Function | Connect to |
|---:|---|---|---|
| 2 | `P1.4` | `D0` marker input (hi-Z, no pull-up) | Optional DUT GPIO (e.g. LED / radio TX / BUSY) |
| 3 | `P1.5` | `D1` marker input (hi-Z, no pull-up) | Optional second DUT GPIO |
| 4 | `P1.6` | I2C `SDA` (open-drain) | INA219 `SDA` |
| 5 | `P1.7` | I2C `SCL` (open-drain) | INA219 `SCL` |
| 12 | `P3.4` | Status LED (active-low default) | On-board LED (1 Hz idle, solid streaming, 5 Hz INA missing) |
| 14 | `P3.6` | USB `D+` (`UDP`) | USB connector D+ (also factory bootloader strap) |
| 15 | `P3.7` | USB `D-` (`UDM`) | USB connector D- |
| 18 | `GND` | Ground | USB GND + INA219 GND + DUT GND (common ground) |
| 19 | `VCC` | 5 V (or 3.3 V) | USB 5 V (or 3.3 V) + INA219 VCC |
| 20 | `V33` | Internal 3.3 V LDO output | 0.1 µF decoupling cap to GND |

All pin assignments and defaults can be adjusted in [include/board_config.h](include/board_config.h).
If your CH552T runs at 5 V while the DUT runs at 3.0 V, power the INA219 VCC from **3.3 V**
(e.g. an external 3.3 V LDO) or ensure the DUT shares GND and never exceeds the CH552T marker pin
voltage. Note that `D0`/`D1` are configured as floating high-Z inputs specifically so they do not
inject pull-up leakage current into a sleeping tag.

### Power path wiring

```
  Supply (3.0 V bench / coin cell) ──► INA219 VIN+ ──[ R_shunt ]──► INA219 VIN- ──► DUT VDD
                                                                                      │
  Common GND ────────────────────────────────────────────────────── INA219 GND ──── DUT GND
```

## Choosing the shunt resistor (`R_shunt`)

The INA219's shunt ADC always has **10 µV / LSB** resolution regardless of PGA setting; the PGA
(`G 0..3`) only sets the full-scale ceiling (`±40 / ±80 / ±160 / ±320 mV`, giving a maximum
dynamic range of 32,000 : 1 at `G 3`).

For an Axsem tag (~2–20 µA target sleep floor, ~10–30 mA EPD refresh, **~55 mA** 15 dBm radio TX):

| `R_shunt` | Resolution | Max I (`G 1` ±80 mV) | Max I (`G 3` ±320 mV) | Drop @ 55 mA | Best for |
|---|---:|---:|---:|---:|---|
| `0.1 Ω` (stock R100) | 100 µA / LSB | 800 mA | 3.2 A | 5.5 mV | High-current boards only; blind below 100 µA |
| `1.0 Ω` | 10 µA / LSB | 80 mA | 320 mA | 55 mV | General MCU profiling + spotting 30–300 µA leaks |
| `2.2 Ω` | 4.5 µA / LSB | 36 mA | 145 mA | 121 mV | Safe single-resistor compromise with room for future 100 mA+ boards |
| **`4.7 Ω` (or `5 Ω`)** | **2.1 µA / LSB** | 17 mA | **68 mA** | **259 mV** | **Best single fixed resistor for Axsem**: captures 55 mA TX peaks without clipping (`G 3`) AND resolves sleep down to ~2 µA (use `TARE` first!) |
| **`10 Ω`** *(firmware default)* | **1.0 µA / LSB** | 8 mA | **32 mA** | 100–250 mV @ 10–25 mA | **Best single fixed resistor for Ganymede (EFR32FG22)**: captures ~10 mA TX + ~25 mA EPD peaks without clipping (`G 3` default) AND resolves EM2 sleep down to ~1 µA |
| `1 Ω + 10 Ω` (jumper/switch) | 10 µA / 0.9 µA | — | 320 mA / 29 mA | 55 mV / cap | Dual-range bench jig: close switch (`R 1000`) for TX/EPD waveforms, open switch (`R 11000` + ≥470 µF across DUT) for sub-2 µA sleep floor |

Because the INA219 has ±10 µV typical (±100 µV max) input offset voltage, run `TARE` with the DUT
disconnected whenever measuring microamp sleep currents on a 2–10 Ω shunt.

## Building

From the repository root (requires SDCC 3.6.0, same toolchain as the Axsem targets):

```bash
python ShelfKit-Firmware/tooling/build-all.py --targets telescopes/hubble
# or a throwaway compile check without touching version.json / build-log.md:
python ShelfKit-Firmware/tooling/build-all.py --targets telescopes/hubble --no-record
```

Output lands in `Release/shelfkit-hubble-latest.hex` (with its `.map` beside it).

## Flashing the CH552T

The CH552T has a factory ROM USB bootloader at `0x3800` (the top 2 KB of the 16 KB flash; the
board file caps application code at 14336 bytes so the bootloader is never overwritten).

- **First flash**: hold `P3.6` (`UDP` / BOOT button) pulled high to 3.3 V while plugging in USB
  (or if the board runs `ch55xduino` on a COM port, open it briefly at 1200 baud with DTR=0 to
  enter the ROM bootloader `VID_4348&PID_55E0`), then flash `Release/shelfkit-hubble-latest.hex`
  with **WCHISPTool** (Windows), **`wchisp`** (`wchisp flash Release/shelfkit-hubble-latest.hex`),
  or **`ch55xtool`** (requires the WinUSB driver bound to `4348:55E0` via Zadig on Windows).
- **Subsequent flashes**: send `BOOT` over the power meter's COM port to jump straight into the
  ROM USB bootloader without touching any button or jumper.
- **USB identity**: enumerates as `VID_CAFE&PID_4013`, serial `HUBBLE-CH552T`, product string
  `ShelfKit Hubble (INA219)`.

## USB CDC serial protocol

Open the COM port at any baud rate (USB CDC ignores baud settings). Send plain ASCII lines
terminated with `\r` or `\n` (case-insensitive). Status/header lines start with `#` so host
scripts can skip them cleanly while parsing CSV data.

| Command | Description |
|---|---|
| `H` / `?` | Print command help |
| `I` | Print firmware version, CH552 chip ID, INA219 probe status, and active config |
| `1` | Take and print a single CSV sample (and update the integrator) |
| `S [ms]` | Start streaming CSV (`S 0` = stream on every fresh INA219 `CNVR` conversion; default `10` ms) |
| `X` | Stop streaming and print the accumulator summary |
| `A` | Print accumulator summary without stopping |
| `Z` | Zero/reset the charge integrator and min/max stats |
| `R <mohm>` | Set shunt resistance in milliohms (e.g. `R 100` for 0.1 Ω, `R 4700` for 4.7 Ω) |
| `G <0..3>` | Set INA219 PGA: `0`=±40 mV, `1`=±80 mV, `2`=±160 mV, `3`=±320 mV |
| `N <0..15>` | Set INA219 ADC mode: `0`=9b (84 µs), `1`=10b (148 µs), `2`=11b (276 µs), `3`=12b (532 µs), `9`..`15`=2×..128× avg (1.06..68.1 ms) |
| `V <16\|32>` | Set INA219 bus voltage range (16 V or 32 V) |
| `M <0\|1>` | `0` = shunt + bus continuous (default), `1` = shunt-only fast continuous |
| `C <addr>` | Change INA219 7-bit I2C address (`0x40..0x4F`) |
| `P <preset>` | Apply preset: `fast` (10-bit, `S 0`), `normal` (12-bit, 10 ms), `sleep` (±40 mV, 64× avg, 100 ms) |
| `TARE [0]` | Average 16 shunt readings with open load and subtract as zero-offset (`TARE 0` clears) |
| `SCAN` | Scan the I2C bus (`0x08..0x77`) and print responding addresses |
| `BOOT` | Detach USB and jump to the CH552 factory ROM USB bootloader (`0x3800`) |

### CSV sample format

```text
# t_ms,vbus_mv,vshunt_10uv,i_ua,p_uw,pins,ovf
12450.312,3012,2581,54915,165403,1,0
```

- `t_ms` — monotonic timestamp in milliseconds with 1 µs fractional precision (`ms.uuu`)
- `vbus_mv` — DUT supply bus voltage in millivolts (4 mV LSB)
- `vshunt_10uv` — tare-adjusted signed shunt voltage in 10 µV units (raw ADC resolution)
- `i_ua` — computed signed current in microamps
- `p_uw` — computed signed power in microwatts
- `pins` — digital marker bitmask (`0..3`: bit 0 = `P1.4`, bit 1 = `P1.5`)
- `ovf` — `1` if hardware OVF or shunt ADC reached PGA full scale (raise `G` or lower `R_shunt`)

### Example Axsem session (4.7 Ω shunt)

```text
R 4700
G 3
TARE          # with tag disconnected
Z             # reconnect tag, reset integrator
S 0           # stream every conversion (~1 ms at 12-bit) during a poll + refresh
X             # prints: # summary ms=... n=... avg_ua=... min_ua=... max_ua=... uAs=... min_vbus_mv=... ovf=0
```
