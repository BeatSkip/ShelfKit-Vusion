# Battery Voltage Measurement & Health Investigation

Read-only investigation of `ShelfKit-Firmware` (AX8052F143 + AX5043 on Vusion 2.6" tags), `ShelfKit-Server`, vendor documentation (`AND9349/D`, `AX8052F143` datasheet, `AX8052-ERR/D`, `LibMF`), and **15,000+ historical readings across 24 tags** in `ShelfKit-Server/data/shelfkit.db` (Nov–Dec 2026).

## Status (2026-12-13, build 1.1.0-63)

The core firmware and server fixes from the action plan below are implemented in **1.1.0-63** (verified by `ShelfKit-Server/tests/smoke.py`; pending hardware testing):

| Item | Where | State |
|---|---|---|
| P0: Park radio after boot LED before Poll #1 | `jupiter/europa/src/main.c` | **done (build 63)** |
| P1: Live settling filter (30 min post-reset, 10 min post-push) & 7-sample rolling median | `ShelfKit-Server/shelfkit/app.py`, `static/app.js` | **done** (inspector shows settled level + `settling` / `last reading` when recovering) |
| P2: Drop `ADCCH0`, median of `CH1..CH3`, rounded fixed-point scaling (fixes ~4 mV bias & every-5th-code gap) | `platform/ax8052/shared/shelfhw/shelfhw.c` | **done (build 63)** (kept busy-wait to avoid `PCON` risk; Standby-during-ADC left out) |
| P3: Loaded `FULLRX` sag (`sag`), die temp (`temp`), refresh sag (`esag`), `SM_PF_TAP` flag, hourly `SM_POLL_EXT4_LEN` poll | `shelfmsg.h`, `label/src/{main.c,img_rx.c}`, `hub/src/main.c`, `store.py`, `app.py`, `static/app.js` | **done (build 63)** (stored in `voltage` table and shown in Tag inspector → **Under load**) |
| P4: Rested CR2450 curve, temperature-normalized `R_int`, `diag.js` / `diagfleet.js` sag & temp plots | `app.py`, `diagstats.py`, `static/diag*.js` | **deferred** until real `sag`/`temp`/`esag` data is collected from hardware |

---

## Executive Summary

The historical database (`shelfkit.db`) and firmware code point to **one dominant firmware bug**, **two secondary measurement weaknesses**, and **three physical CR2450 effects** that together explain all four scenarios the user observed:

1. **Primary bug (proven across 64 real resets in `shelfkit.db`)**: On the **first poll after every reset** (power-up, battery swap, OTA update, rail/radio mode change), `main()` leaves the AX5043 transceiver **ON in `FULLRX` (~9.5 mA)** for the entire 1-second boot delay after a 250 ms blue LED pulse (`jupiter/europa/src/main.c:624-652`). `poll_cb()` therefore measures `VDD` under **~13.6 mA active load** instead of rested — producing a **median −199 mV dip** (up to **−352 mV** on `5F6C` on 2026-12-13).
2. **Self-loading & unsettled first ADC channel**: `shelfhw_measure_vdd()` (`shelfhw.c:624-648`) busy-waits with the 20 MHz CPU running (~3 mA) + ADC (~1.1 mA) = **~4.1 mA** instead of sleeping in Standby (~85 µA + 1.1 mA ≈ 1.2 mA), and averages `ADCCH0VAL` (first wakeup sample) instead of discarding it like `libmf`'s own `adc_measure_temperature()`. On aging/higher-ESR cells (`C7EC`, `F6B3`, `B69F`, `B8D1`, `E1D6`), this creates **16–33 asymmetric downward single-poll dips of −12 to −23 mV per day** (vs 0 dips on fresh cells `0BAB`/`5F6C`).
3. **Unfiltered transients & flat-curve mismatch on the server**: The server feeds every raw poll directly into `tag_vdd` and `battery_percent()` (`app.py:851,2297-2305`), including unsettled post-reset/post-OTA/post-refresh readings and fresh-cell surface-voltage burn-off (>3.05 V), and maps rested coin-cell voltage through a curve better suited to a continuously loaded cell.
4. **Built-in temperature sensor already exists**: The AX8052 has a **factory-calibrated die temperature sensor (±2 °C)** and `libmf` already provides `adc_measure_temperature()` (`0 B` IRAM, `PCON`-safe, ~500 µs / ~0.6 µAs). Pairing a **rested sample** (`vdd_rest`), a **deterministic loaded sample** (`vdd_load` in `FULLRX`), and **die temperature** gives both trustworthy state-of-charge and a direct, temperature-aware internal-resistance (`R_int`) health metric.

---

## 1. How and When VDD Is Measured Today

### 1.1 ADC Setup (`shelfhw_measure_vdd`)

Implementation: `ShelfKit-Firmware/platform/ax8052/shared/shelfhw/shelfhw.c:624-648` (copied from the bootloader's `measurevdd()` at `platform/ax8052/bootloader/src/main.c:98-113`).

| Parameter | Current code | Hardware meaning (`AND9349/D`, `AX8052F143` datasheet) |
|---|---|---|
| **Channels** | `ADCCH0..3CONFIG = 0xD9` (`shelfhw.c:633-636`) | Binary `11011001` = internal `VDDIO` channel on all 4 channels (`AND9349.txt:3780`). Full-scale 10 V, offset 4.5 V: `VDDIO = ADCCHxVAL × 10 / 65536 − 4.5 V` (`AND9349.txt:3805-3816`). |
| **Reference** | Internal 1 V bandgap (`VADCREF = 1.0 V` typ, `0.95–1.05 V` min/max, `AX8052F143-datasheet.txt:1237-1238`) | Trimmed by `flash_apply_calibration()` writing `REF` (`0x7F16`), `POWCTRL0/1`, `ADCTUNE1 = 0x06`, and `ADCCALG00/01/10GAIN0/1` (`platform/ax8052/sdk/libmf/source/flashcal.c`). |
| **Resolution** | 10-bit SAR ADC, hardware-scaled into unsigned 16-bit `ADCCHxVAL` | Raw single-channel LSB = `10 V / 1024 = 9.77 mV`; transmitted resolution = `1/256 V = 3.906 mV`. Gain error 0.8% typ, offset 3 LSB typ, DNL/INL ±1 LSB (`AX8052F143-datasheet.txt:1235-1248`). |
| **Clock & rate** | `ADCCLKSRC = 0x30` (`shelfhw.c:637`), then `0x07` (`shelfhw.c:641`) | Bits `6:3 = 0110` (÷64), bits `2:0 = 000` (`FRCOSC` = 20 MHz) → ADC clock = `312.5 kHz`. Sampling rate = `f_clk / 16 = 19.531 kS/s` (`51.2 µs` per conversion, within 10–500 kHz spec, `AND9349.txt:3713-3750`). |
| **Acquisition / wakeup** | `ADCTUNE0`, `ADCTUNE2` not written by `shelfhw_measure_vdd()` | After reset or Sleep, `ADCTUNE0 = 0x01` (matches required `0x01`, `AND9349.txt:3832`) and `ADCTUNE2 = 0xE8` (`WAKEP = 111` → 12 wakeup cycles, `WAKEC = 010` → 2 cycles, `PMODE = 00` → **No Powersave**, `AND9349.txt:3849-3903`). One 4-channel sweep takes `4 × 51.2 µs ≈ 205 µs` (up to `~820 µs` with 12 wakeup cycles). |
| **CPU wait mode** | Busy-wait: `while (ADCCLKSRC & 0x80);` (`shelfhw.c:639-640`) | CPU runs at 20 MHz FRC (~3.0 mA) + ADC (`IADC = 1.1 mA`, `AX8052F143-datasheet.txt:582`) = **~4.1 mA** during conversion. |
| **Averaging & scaling** | `vdd = (CH0>>2)+(CH1>>2)+(CH2>>2)+(CH3>>2);` `vdd >>= 5; vdd += vdd >> 2; vdd -= 9 << 7;` (`shelfhw.c:642-646`) | Averages all 4 channels **including `CH0`**. Two integer truncations (`>> 5`, then `+= vdd >> 2`) introduce **~3.9 mV downward floor bias** and skip every 5th output code (`raw ≡ 2 mod 5`: verified as 0 counts at `raw = 702, 707, 712, 717, ...` across all 15,000+ rows in `shelfkit.db`). |
| **Shutdown hygiene** | `ADCCLKSRC = 0x07;` (`shelfhw.c:641`) | Turns ADC clock off, but leaves `ADCCHxCONFIG = 0xD9` (V1 erratum `AX8052-errata.txt:78-82` requires `0xFF` before switching clock source; fixed in V1C/V2) and `ADCTUNE2.PMODE = 00`. |

> **USB baseline from `shelfkit.db`**: Regulated 3.3 V tag `15B3` (`n = 85` readings) spans only `3.293–3.312 V` (`raw 843–848`, `stdev = 3.12 mV`, < 1 LSB of `1/256 V`). The ADC itself is very quiet on a stiff supply.

### 1.2 MCU Clock, Loads, and Rest Time on a Normal Idle Poll

Trace of a steady-state idle poll (`SHELF_POLL_IDLE_S = 300 s`, `shelf_config.h:126`):

1. **Between polls**: Radio is in AX5043 deep sleep (`radio_asleep = 1`, `shelfhw.c:692`). MCU is in Sleep (`wtimer_idle(WTFLAG_CANSLEEPCONT | ...)`, `shelfhw.c:799`) clocked only by 32.768 kHz LPXOSC (`SHELF_WAKE_LPXOSC=1` in `jupiter/europa/sdcc-project.json:25`, `wtimer0` at 512 Hz).
2. **Intermediate timer-cap wakes**: Because `SHELF_POLL_ARM_MAX_S = 100` (`shelf_config.h:110`), a 300 s wait wakes briefly at `t = 100 s` and `t = 200 s` to decrement `poll_due_s` (`main.c:465-469`) and re-enter Sleep. Each wake runs `shelfhw_resume_clocks()` (`shelfhw.c:455-476`): `flash_apply_calibration()`, `CLKCON = 0x00` (20 MHz FRCOSC), and `frc_calibrate(8)` (~8 ms in Standby since 1.1.0-56; `frc_calibrate(128)` ≈ 125 ms in builds ≤1.1.0-55).
3. **At `t = 300 s`**: MCU wakes from Sleep, runs `shelfhw_resume_clocks()`, then `wtimer_runcallbacks()` enters `poll_cb()` (`main.c:456`).
4. **Measurement (`main.c:484`)**: `shelfhw_measure_vdd()` runs **before** `shelfhw_radio_wake()` (`main.c:493`).
   - **Loads ON**: 20 MHz CPU (~3 mA) + ADC (~1.1 mA) + whatever the switched rail PA5 draws (`RAIL_HOLD()` keeps flash in DPD, panel in deep sleep, NFC chip, and PA5 pull-up powered; `shelf_rail_off = 1` cuts PA5 completely). Radio is **OFF** (deep sleep).
   - **Rest time since last heavy load**: ~300 s (excluding the tiny 8 ms intermediate wakes at 100 s / 200 s).
5. **After measurement**: Radio wakes into `FULLRX` (`shelfhw_radio_wake()`, `main.c:493`), sends `POLL` (~5 ms TX at 15 dBm / ~55 mA), receives `POLL_RSP`, and `listen_cb()` parks the radio back in deep sleep (`SHELF_LISTEN_QUIET_MS = 0`, `shelf_config.h:69`).

### 1.3 Non-Rested Code Paths (Where the Assumption Breaks)

The comment at `jupiter/europa/src/main.c:479-482` assumes *"Here the cell has rested since the last poll and only the CPU is running."* That assumption is **violated on four paths**:

1. **First poll after ANY reset (power-up, battery insertion, OTA, `SM_OP_SET_RAIL`, `SM_OP_SET_RADIO`)** — **worst offender**:
   - **Bootloader** (`platform/ax8052/bootloader/src/main.c:709-787`): sets `CLKCON = 0x00`, forces XOSC (`OSCFORCERUN |= 0x04`, line 718), runs 128 FRC cal cycles (~125 ms), calls `ota_power_up()` (turns PA5 ON, line 512) and reads SPI flash; if an OTA image is staged, runs CRC check + 500 ms blue LED + internal flash erase/program (~38–43 KB) + 500 ms green LED (`lines 771-779`), then calls `run_application()` (`lines 44-63`).
   - **App `main()`** (`jupiter/europa/src/main.c:563-652`):
     - `shelfhw_init()` (`line 567`): `flash_apply_calibration()`, `turn_off_xosc()`, 128 FRC cal cycles (~125 ms).
     - `shelf_id_boot()` + `shelf_cfg_boot()` (`lines 577-578`): cycles PA5, reads SPI flash (on a brand-new/used tag, `wipe_owned_sectors()` erases 13 sectors, `shelf_id.c:43-52`).
     - `nfc_cfg_fd()` + `epd_boot_sleep()` (`lines 595-600`).
     - **`sl_init()` (`line 624`)**: calls `axradio_init()` + `axradio_set_mode(AXRADIO_MODE_ASYNC_RECEIVE)` (`shelflink.c:150`). **The AX5043 is now ON in `FULLRX` (~9.5 mA), and `radio_asleep` is initialized to `0` (`main.c:76`).**
     - **`shelfhw_led_pulse(SHELFHW_LED_BLUE, 250)` (`line 645`)**: 250 ms blocking LED pulse (~10–20 mA est.) **on top of `FULLRX`**.
     - **`arm_poll(1)` (`line 652`)**: waits 1 second in Standby **with `FULLRX` still ON** (`listen_timer` is not armed until `poll_cb()`).
     - **`poll_cb()` fires at `up = 1 s`**: `radio_asleep` is still `0`, so `shelfhw_measure_vdd()` (`line 484`) runs while **`FULLRX` (~9.5 mA) + CPU (~3 mA) + ADC (~1.1 mA) ≈ 13.6 mA** is actively loading the cell, only 1 s after the 250 ms LED and boot/OTA burst!
2. **NFC tap + 5 s follow-up** (`main.c:661-676, 127-130`):
   - A tap fires a 50 ms blue LED pulse (`main.c:671`) and calls `arm_poll(1)` (sampled 1 s after LED), then `next_interval()` arms a follow-up poll `SHELF_NFC_FOLLOW_S = 5 s` later (`main.c:71,128`).
3. **Post-image refresh burst/cooldown** (`main.c:442-447`, `img_rx.c:217-283`):
   - Receiving an image arms `SHELF_POLL_ACTIVE_S = 30 s` (`main.c:446`). During the ~15 s refresh waveform (~8 mA booster load), `poll_cb()` sees `img_rx_active()` and re-arms 30 s (`main.c:474-476`). Once `refresh_done()` finishes, the next poll samples **0–30 s** after a 15-second 8 mA load.
4. **Server side (`ShelfKit-Server`)**:
   - `app.py:851,890` stores every poll's `vdd` into `voltage(hex_id, at, raw, fw)` and overwrites `self.tag_vdd[addr]` immediately.
   - `app.py:2297-2305` (`_vdd_of`) computes live volts and `battery_percent()` straight from the single newest `self.tag_vdd` reading, with **no filtering or settling window**.
   - `diagstats.py:23,237` already skips `FW_SETTLE_S = 1800 s` after a firmware version change *only* inside per-firmware comparison stretches, not in per-tag live SoC, `voltage_history()`, or after non-OTA resets / battery changes / image pushes.

---

## 2. Why Readings Vary in the Four User Scenarios

Each scenario below separates **verified code & `shelfkit.db` facts** from **cell/silicon physics** (marked *est.*).

### 2.1 After a Battery Change

- **Code & DB facts**:
  - Inserting a fresh cell triggers a cold boot → Poll #1 runs under ~13.6 mA (`FULLRX` + CPU + ADC) 1 s after the 250 ms blue LED.
  - Real trace from `shelfkit.db` (`5F6C`, 2026-12-13, fresh cell):
    - `21:13:02` (`up = 1 s`, Poll #1 under `FULLRX`): **`3.105 V`**
    - `21:13:52` (`up = 51 s`, rested): **`3.215 V`** (+110 mV jump once radio slept!)
    - After OTA + recovery (`21:18:43` → `21:44:45`): **`3.105 V → 3.066 V`** (−39 mV in 26 min)
  - Similar fresh-cell trajectories in `shelfkit.db`: `F466` (11-13: `3.098 → 3.266 → 3.102 V` over 28 min); `55FD` (11-14: `3.102 → 3.227 → 3.160 V` over 12 min).
- **Physics (*est.*)**:
  - **Surface-voltage burn-off**: A new Li/MnO₂ CR2450 rests at **3.20–3.30 V** open-circuit due to higher-valence surface manganese oxides. The first ~1–2% of capacity (~5–10 mAh) drops this down onto the flat **2.95–3.00 V** bulk plateau. On a linear regression (`app.py:564`), this looks like a frightening "−40 to −100 mV/day" drain even when the tag is drawing microamps.
  - **Passivation / depassivation**: Cells stored on the shelf build a thin Li-electrolyte passivation film (SEI) that temporarily elevates `R_int` (20–50 Ω, *est.*). The initial boot + LED + radio pulses partially break down the film, so voltage can briefly *dip* then *climb* over the first minutes to hours.

### 2.2 After a Firmware Upload (OTA or Serial Flash)

- **Code & DB facts**:
  - OTA receives ~38–43 KB in `FULLRX` while erasing/writing SPI flash (`fw_rx.c:116-384`), resets via `PCON |= 0x10`, then the bootloader verifies CRC, erases and programs internal flash, flashes blue 500 ms + green 500 ms LEDs, and jumps to the app (250 ms blue LED + 1 s `FULLRX` → Poll #1).
  - Across **`n = 64` battery-powered resets (`up ≤ 10 s`) in `shelfkit.db`**:
    - **Poll #1 → Poll #2**: median jump **`+173.8 mV`** (mean `+151.9 mV`).
    - **Poll #1 → Steady state (Polls #3..#6)**: median jump **`+199.2 mV`** (mean `+181.4 mV`).
    - Concrete examples from `shelfkit.db`:
      - `5F6C` (12-13, OTA 54→55): `3.215 V` (pre-OTA) → **`2.863 V`** (`up=1s`, **−352 mV**) → `3.020 V` (+31 s) → `3.062 V` (+61 s) → `3.105 V` (+4 min).
      - `F466` (11-14, OTA 50): **`2.617 V`** (`+0s`) → `2.855 V` (`+30s`) → `2.895 V` (`+210s`) → `2.910 V` (`+390s`) → `2.914 V` (`+570s`) (**+297 mV** total recovery).
      - `B8D1` (11-14, OTA 50): **`2.602 V`** (`+0s`) → `2.816 V` (`+30s`) → `2.875 V` (`+210s`) → `2.895 V` (`+871s`) (**+293 mV** recovery).
- **Physics (*est.*)**:
  - **Two distinct recovery phases** are directly visible in the DB numbers above:
    1. **Ohmic drop (`ΔV_ohm = I × R_int`, ~150–250 mV)**: Instantaneous collapse during Poll #1's ~13.6 mA `FULLRX`+CPU+ADC load (`13.6 mA × 12–18 Ω ≈ 163–245 mV`). Gone by Poll #2 once the radio sleeps.
    2. **Electrochemical concentration polarization (~25–80 mV)**: After sustained multi-second OTA flash/LED load (~100–250 mAs), lithium-ion concentration gradients in the porous MnO₂ cathode take **5–30 minutes** to diffuse back to equilibrium OCV. That is why Poll #2 (+30 s) is still 30–60 mV below Polls #4–#6 (+6–15 min).

### 2.3 After a Restart / Reset (and ADC Calibration Behavior)

- **Code & DB facts**:
  - **Boot Poll #1 bug**: Any restart (watchdog/software reset, `SM_OP_SET_RAIL`, `SM_OP_SET_RADIO`, battery contact bounce) executes the same `sl_init()` + 250 ms LED + 1 s `FULLRX` path (`main.c:624-652`), causing a **~150–250 mV dip** on Poll #1.
  - **ADC calibration IS preserved (verified in code)**: `flash_apply_calibration()` is called at boot (`shelfhw.c:524`) **and** after every Sleep wake (`shelfhw.c:457`). Inspecting `platform/ax8052/sdk/libmf/source/flashcal.c` confirms it verifies the CRC-8 of the factory calibration sector (`0xFC00`) and restores `POWCTRL0`, `POWCTRL1`, `REF`, `ADCTUNE1 = 0x06`, `ADCCALG00/01/10GAIN0/1`, `ADCCALTEMPGAIN0/1`, and `ADCCALTEMPOFFS0/1` (falling back to hardcoded nominal constants if the cal sector is absent/corrupt). So calibration loss on reset/Sleep is **not** the cause of post-reset jumps.
  - **Asymmetric single-poll dips on aging cells (DB finding)**: During the completely quiet 24 h stretch (`2026-11-15 18:00 .. 11-16 18:00`, no OTA), fresh cells (`0BAB`, `5F6C`) had **0 dips ≥10 mV**, whereas draining/higher-ESR cells showed strongly asymmetric downward single-poll glitches:
    - `C7EC` (−39.7 mV/d): **33 dips ≤ −10 mV** (median −15.6 mV) vs 14 upward
    - `F6B3` (−30.9 mV/d): **26 dips** (median −15.6 mV) vs 2 upward
    - `B8D1` (−18.9 mV/d): **24 dips** (median −11.7 mV) vs 4 upward
    - `E1D6` (−21.7 mV/d): **21 dips** (median −15.6 mV) vs 1 upward
    - `B69F` (−19.3 mV/d): **16 dips** (median −15.6 mV) vs 1 upward
    - **Mechanism**: `shelfhw_measure_vdd()` draws ~4.1 mA (CPU + ADC) right after the wake-up FRC calibration burst (125 ms in builds ≤1.1.0-55, 8 ms in 1.1.0-56+) and includes the unsettled `ADCCH0` wakeup conversion. On higher-ESR cells, brief supply droop or ADC inrush pulls readings downward, never upward.
  - **Post-image push dips (DB finding)**: Across done image pushes in `jobs`, the first poll 25–31 s after refresh end dropped a median **−19.5 mV** (up to −27.3 mV), recovering to −7.8 mV by 4 min.
  - **Erratum note**: `AX8052-errata.txt:184-189` documents missing codes at mid-scale (`0x8000` = 0.5 V in `VDDIO` mode, far below the 2.0–3.3 V battery range at `0xA666–0xC7AE`), so mid-scale missing codes do not explain 2.6–3.1 V battery jitter. The every-5th-code gap (`702, 707, ...`) is purely arithmetic from `vdd += vdd >> 2`.

### 2.4 After a Temperature Change

- **DB facts**:
  - Across 18 concurrent tags during the quiet 24 h window (`Nov 15 18:00 – Nov 16 18:00`), the synchronized fleet-wide median varied by **~8 mV** peak-to-peak (evening −3.9 mV → morning +3.9 mV), and over Nov 15–20 (excluding OTA) by **~15–23 mV** — consistent with a mild indoor diurnal temperature swing of ~3–5 °C.
- **Physics (*est.*)**:
  - **CR2450 open-circuit voltage `V_oc(T)`**: Weak temperature dependence on Li/MnO₂ (~**+0.2 to +0.5 mV/°C**, *est.*, i.e. ~4–10 mV per 20 °C). Rested OCV shifts modestly with temperature.
  - **CR2450 internal resistance `R_int(T)` (the dominant thermal effect)**: Ionic conductivity of the organic electrolyte follows an Arrhenius curve. A typical CR2450 with **10–15 Ω at 23 °C** climbs to **~30–60 Ω at 0 °C** and **>100–200 Ω at −10 °C** (*est.*, Murata/Panasonic CR2450 datasheets).
    - Under the current ~4.1 mA CPU+ADC measurement load: a 23 °C → 0 °C drop adds **~100–200 mV** of apparent sag even on a "rested" poll!
    - Under a ~13.6 mA `FULLRX` or ~55 mA TX burst: the same temperature drop adds **300–1000+ mV** of sag, easily triggering brown-out resets (`VBOUT ≈ 1.3 V`, `VDD_IO min = 1.8 V`, `AX8052F143-datasheet.txt:498,513`) on a half-full cold cell.
  - **AX8052 `VADCREF` temperature drift**: Datasheet gives `0.95–1.05 V` over −40..+85 °C without a separate ppm/°C line (`AX8052F143-datasheet.txt:1237`). Typical CMOS bandgap drift (~50–150 ppm/°C, *est.*) equals only **~3–9 mV at 3.0 V over a 20 °C swing** — negligible compared to battery `R_int(T)`.

### 2.5 On-Chip Temperature Sensor Availability

- **AX8052 MCU**: **Yes — built-in, factory-calibrated, ready to use in `libmf`.**
  - `ADCCHxCONFIG = 0xD8` (`AND9349.txt:3778`).
  - Specs (`AX8052F143-datasheet.txt:1275-1282`): range **−40 to +85 °C**, resolution **0.1607 °C/LSB**, factory-calibrated accuracy **±2 °C** (trims `ADCCALTEMPGAIN`/`ADCCALTEMPOFFS` are already loaded by `flash_apply_calibration()` at boot and on every Sleep wake!).
  - **`libmf` implementation (`platform/ax8052/sdk/libmf/source/adctemp.c:153-292`)**: `int16_t adc_measure_temperature(void)` returns `°C × 256` (Q8.8). Checked line-by-line in assembly:
    - Uses **0 bytes of IRAM and 0 bytes of XRAM** (registers `r0–r7`, `a`, `b`, `dptr` only).
    - Sets `ADCTUNE0=0x01`, `ADCTUNE1=0x06`, `ADCTUNE2=0x00`, `ADCCLKSRC=0x30`, samples all 4 channels `0xD8`, **discards `CH0`**, returns **median of `CH1..3`**, and restores all registers.
    - Enters Standby during conversion (satisfying the V1/V1C erratum `AX8052-errata.txt:143-180`) using `mov a,_PCON; anl a,#0x0c; orl a,#0x01; mov _PCON,a` — **safely masks `PCON.SWRESET`**, so it will **not** boot-loop after OTA!
    - Cost: **~500 µs** in Standby + ADC ≈ **~0.6 µAs** (~0.002 µA average at 300 s).
- **AX5043 Radio**: No dedicated internal temperature sensor (`GPADC13` in `AND9347.txt:5020-5053` only samples external pins `GPADC1/GPADC2`). Use the AX8052 sensor.

---

## 3. Concrete Firmware & Protocol Proposal

### 3.1 Fix the Boot / Reset Poll #1 Load Bug

In `ShelfKit-Firmware/jupiter/europa/src/main.c:645-652`, right after `shelfhw_led_pulse(SHELFHW_LED_BLUE, SHELFHW_LED_BOOT_PULSE_MS)`:
- Under `#if SHELF_RADIO_SLEEP`, immediately park the radio:
  ```c
  shelfhw_radio_sleep();
  radio_asleep = 1;
  ```
- **Effect**: Eliminates the 1-second idle `FULLRX` waste at boot (power audit P14, ~9.5 mAs saved per boot) **and** ensures Poll #1's `vdd_rest` is taken with the radio in deep sleep rather than under 13.6 mA `FULLRX` load (removing ~150–200 mV of the boot-poll dip immediately; remaining post-OTA polarization is handled by the server settling window).

### 3.2 Upgrade `shelfhw_measure_vdd()` (Low-Load, Settled, Rounded)

In `ShelfKit-Firmware/platform/ax8052/shared/shelfhw/shelfhw.c:624-648`:

1. **Enter Standby during conversion** (mirroring `adctemp.c:188-203` — either via `enter_standby()` with `EIE_6 = 1`, `EA = 0`, never raw `PCON |=`): cuts measurement self-load from **~4.1 mA → ~1.2 mA**, eliminating ~70% of self-sag and asymmetric dips on aging cells.
2. **Explicitly configure `ADCTUNE0 = 0x01`, `ADCTUNE1 = 0x06`, `ADCTUNE2 = 0x00`** before conversion, and set `ADCCH0..3CONFIG = 0xFF`, `ADCCLKSRC = 0x07`, `ADCTUNE2 = 0x02` (`PMODE = 10`, power off between bursts) afterwards.
3. **Discard `ADCCH0VAL` (wakeup sample)** and take the **median (or mean) of `ADCCH1VAL`, `ADCCH2VAL`, `ADCCH3VAL`**, optionally running 2 sweeps (6 settled samples) for `vdd_rest` (median of 3 per sweep, averaged).
4. **Fix integer truncation**: From a 16-bit average `a` (representing `0..10 V` across `0..65535`), compute `volts * 256` with rounding and no 5th-code gap:
   - `raw = (uint16_t)(((uint32_t)a * 10u + 128u) >> 8) - (9u << 7);` (uses XRAM scratch or register arithmetic; `0 B` IRAM if kept in static `__xdata` scratch or a small non-reentrant helper).
5. **Cost**:
   - **Current**: 1 sweep (~0.25 ms at ~1.2 mA) = **~0.3 µAs**; 2 sweeps = **~0.6 µAs** (~0.002 µA average at 300 s — negligible).
   - **IRAM**: **0 B** (move `vdd` / scratch to `static __xdata` or registers; note `shelfhw_measure_vdd` does not need `__reentrant` — it is only called from main-loop context, never through a 2+-arg function pointer or ISR, so dropping `__reentrant` actually *frees* IRAM stack!).

### 3.3 Dual-Sample Strategy: Rested (`vdd_rest`) + Loaded (`vdd_load`) + Panel (`epd_sag`) + Temperature (`temp_c`)

| Sample | Where in code | Exact load & timing | What it measures | Power cost (est.) |
|---|---|---|---|---|
| **`vdd_rest`** (OCV proxy) | `poll_cb()` (`main.c:484`), **before** `shelfhw_radio_wake()` | Radio in deep sleep, MCU in Standby during ADC (~1.2 mA total), PA5 in tag's normal idle mode (`RAIL_HOLD` or off). Cell has rested ≥300 s on idle polls. | True rested cell voltage (State of Charge). | ~0.6 µAs (~0.002 µA avg @ 300 s) |
| **`vdd_load`** (deterministic radio sag) | `poll_cb()` (`main.c:501`), **right after** `shelfhw_radio_wake()` succeeds and settles | Radio in **`FULLRX` (~9.5 mA)** + MCU Standby + ADC (~1.2 mA) ≈ **10.7 mA** steady load, *before* `sl_send()` (independent of retry count or hub traffic). | `sag = vdd_rest − vdd_load` → direct internal-resistance proxy: **`R_int ≈ sag / 9.5 mA`** (same-poll, zero lag!). | ~0.3 ms extra `FULLRX` ≈ **~3.2 µAs** (~0.011 µA avg @ 300 s) |
| **`epd_sag`** (optional panel sag) | `img_rx.c:refresh_cb()` (`line 251`) once at `r_n == 50` (~5 s into the ~15 s refresh waveform) | Radio parked; panel booster actively driving glass (~8 mA) + Standby + ADC ≈ **9.2 mA** sustained load. Store `epd_vdd_min` in `__xdata`, compute `epd_sag = last_vdd_rest − epd_vdd_min`. | Sustained-load sag under the heaviest multi-second event (catches cells that pass short radio pulses but brown out on redraws). | ~0.3 µAs per image refresh (effectively zero) |
| **`temp_c`** (die temperature) | `poll_cb()` (`main.c:484`), right after `vdd_rest` (only when sending extended telemetry) | `adc_measure_temperature()` (`libmfadc.h`), Standby during conversion, radio asleep (no RF self-heating!). | Ambient/tag temperature (±2 °C) to separate cold-induced `R_int` rises from battery aging. | ~0.6 µAs once/hour (~0.0002 µA avg) |

> **Why `vdd_load` right after `shelfhw_radio_wake()` instead of `on_done()`?**
> 1. **Same-poll pairing**: `vdd_rest` and `vdd_load` are taken ~10 ms apart in the same `poll_cb()`, so temperature and SoC cancel out completely in `sag = vdd_rest − vdd_load`.
> 2. **Constant load**: `FULLRX` is a fixed ~9.5 mA step regardless of whether a poll succeeds on attempt 1 or retries 4 times (`att=1..4`). (Sampling in `on_done()` would mix 1-attempt and 4-attempt TX bursts and report with a 1-poll delay.)
> 3. **Already awake**: `shelfhw_radio_wake()` (`shelfhw.c:756-760`) already waits ~4 ms in `FULLRX` for crystal/PLL lock; running one ~0.25 ms ADC sweep immediately afterwards costs ~3 µAs and needs no radio mode transitions.

### 3.4 IRAM, XRAM, and Hardware Constraints Check

- **IRAM**: Currently **0 bytes spare** (`jupiter/europa/build/firmware.mem:21-22`: stack at `0x66`, 154 B headroom). Every new state variable goes in `static ... __xdata`:
  - `vdd_rest` (2 B), `vdd_load` (2 B), `epd_sag` (1 B), `temp_c` (1 B), `diag_polls` counter (1 B) = **7 bytes of `__xdata`** (1,047 / 8,192 B used in label `.mem`, or ~4,961 B with `SL_WINDOW` — plenty of room).
  - `adc_measure_temperature()` uses **0 B IRAM, 0 B XRAM**.
- **PCON**: Never write `PCON` directly in app code; use `enter_standby()` and `adc_measure_temperature()` (both mask `PCON` to `0x0C` before setting bit 0, verified in `adctemp.c:192-195`).
- **XOSC**: Never touch `OSCFORCERUN` bit 2; ADC uses `ADCCLKSRC = 0x30` (`FRCOSC / 64`).

### 3.5 Backward-Compatible Wire Protocol & Hub `POLL` Line

**Critical layout constraint** (`ShelfKit-Firmware/common/shelflink/inc/shelfmsg.h:21-54`):
- Normal poll: `SM_POLL_LEN = 6` (`[0..1] up`, `[2] att`, `[3] rssi`, `[4..5] vdd`).
- Extended polls already occupy bytes `[6..19]`:
  - `SM_POLL_EXT_LEN = 15` (`[6..10] fw`, `[11..14] avg_ua/life_d`)
  - `SM_POLL_EXT2_LEN = 18` (`[15..17] img_st/ds`)
  - `SM_POLL_EXT3_LEN = 20` (`[18] radio`, `[19] flags`: `SM_PF_RAIL_OFF = 0x01`, `SM_PF_FALLBACK = 0x02`)
- Therefore, **do not expand the 6-byte normal poll to 8 bytes** — bytes `[6..7]` would collide with `SM_POLL_FW_MAJOR/MINOR` when `hub/src/main.c:93-131` dispatches by `rx->len`.

**Recommended backward-compatible extension (`SM_POLL_EXT4_LEN = 23`)**:

1. **New bytes at `[20..22]` in `shelfmsg.h`** (all inside `SL_MAX_PAYLOAD`, even on 32-byte legacy builds):
   - `[20] SM_POLL_SAG`: `uint8_t`, `clamp(vdd_rest − vdd_load, 0..254)` in `1/256 V` (`3.906 mV/LSB`, range `0..0.992 V`; `0xFF` = not measured).
   - `[21] SM_POLL_TEMP`: `int8_t`, whole °C from `(int8_t)((adc_measure_temperature() + 128) >> 8)` (range `−127..+127 °C`; `−128 / 0x80` = not measured).
   - `[22] SM_POLL_EPD_SAG`: `uint8_t`, `clamp(last_vdd_rest − epd_vdd_min, 0..254)` in `1/256 V` (`0xFF` = no refresh since boot).
2. **Distinguish periodic telemetry from NFC taps in `SM_POLL_FLAGS` (byte 19)**:
   - Add `#define SM_PF_TAP 0x04` (set when `nfc_seen` triggered the poll) and `#define SM_PF_UNSETTLED 0x08` (set when `up < 60` or `< 60 s` since last LED/refresh/active burst).
   - Why this matters: `app.py:822` (`_is_tap()`) currently assumes *any* `fw=` poll with `up ≥ 30 s` is a phone tap. Sending periodic extended polls without `SM_PF_TAP` (or flagging it) would fire false `@app.on_tap` callbacks!
3. **Cadence**:
   - Normal idle polls stay **6 bytes** (`SM_POLL_LEN`), carrying the improved rested `vdd_rest`.
   - Send `SM_POLL_EXT4_LEN` (23 bytes) on: (a) boot/reset, (b) NFC tap (with `SM_PF_TAP`), (c) first quiet poll after an image refresh (delivers `epd_sag`), and (d) **every 12th idle poll (~1/hour at 300 s)**.
   - **Air-time cost**: 17 extra bytes once per hour at 50 kbit/s effective (100 kchip/s rate-½ FEC) = `2.7 ms × 55 mA = 149 µAs/hr` = **`0.041 µA` average** (~0.2% of a 20 µA 3-year budget).
4. **Hub `POLL` line (`probes/galileo/src/main.c:125-132`)**:
   - Append only when `rx->len >= SM_POLL_EXT4_LEN`:
     ```
     ... radio=0 pf=00 sag=24 temp=21 esag=ff
     ```
     (`sag=` and `esag=` as 2-digit hex in `1/256 V`, `temp=` as signed decimal °C; omit `esag=` when `0xFF`).
   - **Compatibility**: Old hubs silently ignore bytes 20..22; old servers ignore unknown `key=val` tokens because `app.py` parses with targeted regexes (`RE_POLL_VDD`, `RE_POLL_FW`, etc.); old tags send `len ≤ 20` and work unchanged.

---

## 4. Server-Side Processing, Curve, and Visualization

### 4.1 Database Schema (`ShelfKit-Server/shelfkit/store.py`)

Bump `SCHEMA_VERSION` `10 → 11` with nullable columns on `voltage` (zero migration cost, existing rows stay valid):

```sql
ALTER TABLE voltage ADD COLUMN sag      INTEGER;  -- raw 1/256 V (vdd_rest - vdd_load)
ALTER TABLE voltage ADD COLUMN temp_c   INTEGER;  -- deg C (AX8052 die sensor)
ALTER TABLE voltage ADD COLUMN epd_sag  INTEGER;  -- raw 1/256 V during last refresh
ALTER TABLE voltage ADD COLUMN uptime_s INTEGER;  -- tag up= seconds from POLL line
ALTER TABLE voltage ADD COLUMN flags    INTEGER;  -- bitmask: reset/post-push/tap/unsettled
```

(Store `uptime_s` on **every** poll — the hub already prints `up=<N>s` on every 6-byte poll, `hub/src/main.c:86-88`! Right now `app.py:821` parses `RE_POLL_UP` only for tap detection and `fw_reports`, not for `voltage`.)

### 4.2 Filtering for Trustworthy State of Charge

1. **Tag & exclude unsettled polls from SoC and drain regression** (keep them in `voltage` so resets/sags stay visible on the chart):
   - **Post-reset / OTA / battery swap**: Ignore readings for **`30 min` (`1800 s`)** after any reset (`uptime_s < prev_uptime_s` or `uptime_s < 60` or `fw_reports` with `uptime_s < 30`) — extending `diagstats.py:23`'s `FW_SETTLE_S = 1800` to *all* resets and live SoC.
   - **Post-image push / NFC tap**: Ignore readings within **`10 min` (`600 s`)** after a completed `image`/`service` job (`jobs` table) or when `dt < 0.5 * interval` (tap + 5 s follow-up + 30 s burst).
   - **Fresh-cell surface burn-off**: When computing `drain_mv_per_day` in `app.py:559-564` and `diagstats.py:41-62`, exclude the first 24 h after a >+200 mV upward jump (battery change) or readings >3.02 V so fresh-cell settling doesn't report fake −50 mV/day drain.
2. **Rolling median — NOT rolling minimum — for rested SoC**:
   - Because rested-poll noise is **asymmetric downward** (Section 2.3: aging cells dip −12 to −23 mV downward, never upward), a **rolling minimum** locks onto load glitches and under-reports SoC.
   - Use a **rolling median of the last 7–12 rested polls** (~35–60 min at 300 s; or 24 h median for fleet-level slow trends) to compute `V_rested_filtered`.
   - Add small upward hysteresis on the displayed `%` badge (e.g., ignore <+15 mV noise; snap immediately on >+80 mV battery swap) so the badge doesn't bounce by ±2% between polls.
   - Reserve **rolling minimum / 10th percentile** for **`vdd_load = vdd_rest − sag`** (and **rolling 90th percentile** for **`sag`**), where worst-case drop is precisely what you want to see!

### 4.3 Temperature Compensation

1. **Rested voltage (`V_oc`)**: Once `temp_c` is logged, apply a mild linear compensation referenced to `23 °C`:
   - `V_oc_23 = V_rested − k_oc × (temp_c − 23.0)` with initial `k_oc ≈ +0.0004 V/°C` (*est.*, ±8 mV over ±20 °C). Fit `k_oc` empirically from the fleet after a few days of real `temp_c` data (this automatically captures `CR2450 OCV tempco + AX8052 VREF tempco` together).
2. **Internal resistance (`R_int`) — where temperature matters most**:
   - Compute raw `R_int_ohm = (sag_v) / 0.0095` (using the deterministic ~9.5 mA `FULLRX` delta).
   - Cold cells exhibit 2–5× higher `R_int` without being empty. Either display `R_int` alongside `temp_c`, or normalize to 23 °C using an empirical Arrhenius factor `R_int_23 ≈ R_int(T) × exp(−β × (1/(T+273.15) − 1/296.15))` (typical CR2450 `β ≈ 2500–3500 K`, *est.* — roughly halving `R_int` per +20 °C; calibrate on one fridge-tested tag!).
   - **User-facing clarity**: When `R_int` is high AND `temp_c < 10 °C`, label it *"High sag (cold: 4 °C)"* rather than *"Replace battery"*.

### 4.4 Improved CR2450 Voltage → Percent Curve + Load Derating

**Problem with the current curve (`ShelfKit-Server/shelfkit/app.py:103-104`)**:
```python
CR2450_CURVE = ((3.0, 100), (2.9, 88), (2.8, 72), (2.7, 52), (2.6, 32),
                (2.5, 16), (2.4, 6), (2.3, 0))
```
A rested CR2450 at ~20–50 µA average draw spends ~70% of its life between `2.95 V` and `2.83 V` (*est.*, Murata/Panasonic CR2450 low-rate discharge curves), then falls off a cliff below `2.75 V`. Calling `2.70 V = 52%` and `2.60 V = 32%` dramatically **overstates** remaining life for a rested reading — at `2.60 V` rested, `R_int` is typically >40–60 Ω (*est.*), meaning a 55 mA TX burst drops VDD toward the 1.8 V minimum supply and the tag is already near end-of-life!

**Proposed two-part battery level**:

1. **Rested-OCV curve (`CR2450_RESTED_CURVE`, at 23 °C — *estimate, calibrate against `power_runs` discharge-to-death logs*)**:
   ```python
   CR2450_RESTED_CURVE = (
       (3.00, 100), (2.95, 90), (2.90, 75), (2.85, 55),
       (2.80, 35),  (2.75, 20), (2.70, 10), (2.60, 3), (2.50, 0),
   )
   ```
   *(Keep `V_rested > 3.00 V` clamped to `100%` so fresh-cell 3.2 V burn-off stays at 100%.)*
2. **Loaded-headroom derating (the bridge between SoC and sag)**:
   - Estimate worst-case TX-burst voltage from `vdd_rest` and `R_int`: `V_tx_est ≈ V_rested − 0.055 × R_int` (or directly monitor `V_load = V_rested − sag` at 9.5 mA and `V_epd = V_rested − epd_sag`).
   - If `V_load < 2.50 V` (or `R_int > 45 Ω` at room temp, `temp_c ≥ 15 °C`), cap displayed usable SoC (e.g. `≤ 15%`) and flag **"Weak under load"** — catching high-ESR/defective cells even when their rested OCV still reads 2.85 V.

### 4.5 What to Plot for Sag & Internal Resistance (`diag.js`, `diagfleet.js`)

1. **Tag Diagnostics — Voltage Chart** (`static/diag.js`):
   - **Primary line (solid)**: Filtered rested voltage (`V_rested` rolling median).
   - **Loaded envelope (shaded band below primary line, dashed lower edge)**: `V_load = V_rested − sag` (and optional orange dots for `V_epd = V_rested − epd_sag` after refreshes). Visually communicates *"how much headroom is left before the tag browns out"* at a glance.
   - **Unsettled points**: Draw post-reset/post-OTA/post-push raw readings as faint muted dots excluded from the main line and y-axis auto-scale (so one −300 mV OTA dip doesn't squash a 7-day chart).
2. **Tag Diagnostics — Health / Impedance Strip** (new compact panel below the voltage chart):
   - Left axis: **Internal resistance `R_int` (Ω)** (`sag / 9.5 mA`) — stays flat at ~10–20 Ω for most of a cell's life and climbs steeply (→ 40–100+ Ω) as an early end-of-life warning weeks before rested OCV collapses!
   - Right axis (secondary line): **Temperature (°C)** — makes cold-induced `R_int` rises immediately obvious.
3. **Fleet View** (`static/diagfleet.js`):
   - Show filtered **Battery % (rested)** + a **Sag / R_int** badge (`e.g. 14 Ω` or `−130 mV`), sorting/warning separately for *"Low voltage"* vs *"High impedance"* vs *"Cold"*.

---

## 5. Prioritized Action Plan

| Priority | Change | Files | Cost (IRAM / Power) | Expected effect |
|---|---|---|---|---|
| **P0** | **Park radio immediately after boot LED** (`shelfhw_radio_sleep(); radio_asleep = 1;`) before `arm_poll(1)` | `jupiter/europa/src/main.c` | 0 B IRAM / **saves ~9.5 mAs/boot** | Eliminates the ~150–250 mV Poll #1 `FULLRX` dip after every battery swap, OTA, and restart. |
| **P1** | **Server filtering & settling window** (store `uptime_s`, exclude 30 min post-reset & 10 min post-push from SoC/drain, rolling median of 7–12 rested polls, exclude fresh-cell >3.02 V burn-off from drain slope) | `ShelfKit-Server/shelfkit/{app.py,store.py,diagstats.py}` | No firmware change | Works **immediately on existing fleet**; eliminates post-OTA/post-push/post-swap SoC swings and fake drain alerts. |
| **P2** | **Upgrade `shelfhw_measure_vdd()`** (Standby during conversion, discard `CH0`, average `CH1..3`, fix `>> 5` truncation, explicit `ADCTUNE0/1/2` + `0xFF` cleanup) | `platform/ax8052/shared/shelfhw/shelfhw.c` | **Frees IRAM** (drop `__reentrant`) / ~0.3 µAs (saves ~0.7 µAs vs busy-wait) | Cuts measurement self-load from ~4.1 mA → ~1.2 mA; eliminates the −12..−23 mV asymmetric dips on aging cells and the every-5th-code gap. |
| **P3** | **Add `vdd_load` (post-`shelfhw_radio_wake` `FULLRX` sag) + `adc_measure_temperature()` + optional `epd_sag` in `SM_POLL_EXT4_LEN` (23 B), sent hourly + on boot/tap/post-refresh** (with `SM_PF_TAP` flag) | `common/shelflink/inc/shelfmsg.h`, `jupiter/europa/src/{main.c,img_rx.c}`, `probes/galileo/src/main.c` | 0 B IRAM, 7 B `__xdata` / **+0.05 µA avg** | Delivers same-poll `sag` (`R_int` proxy) and ±2 °C die temperature with full backward compatibility. |
| **P4** | **Update CR2450 rested curve + load/temperature-aware health & sag plots** | `ShelfKit-Server/shelfkit/{app.py,store.py,diagstats.py}`, `static/{diag.js,diagfleet.js}` | Server-only | Realistic battery % on the flat CR2450 plateau, early `R_int` end-of-life warning, and clear separation of cold vs dying cells. |
