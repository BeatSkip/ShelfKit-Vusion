# Europa (`5F6C`) Hubble Power Study — 2026-12-15

First direct current measurements on a Vusion 2.6" BWR (**Europa**, `AX8052F143` + `AX5043`, unit `5F6C`) using **Hubble** (`telescopes/hubble`, CH552T + INA219, 10 Ω shunt, `1.0 µA/LSB`, `COM8`, `fw=1.1.1-71`) wired in series directly with `5F6C`'s CR2450 battery terminals at **3.332 V** (no serial adapter or debugger attached).

> **Zero-offset note:** Open-load check (tag `+` disconnected) measured **`+15–16 µA`** INA219 `VIN-` input bias current across the 10 Ω shunt (`ofs_10uv=0`). All **"true"** currents below subtract this deterministic `16 µA` offset (or were measured with `TARE` active).

---

## 1. Summary of Measured Baselines (`5F6C`, `fw=1.1.1-70`, 300 s polls)

| Mode | Raw Hubble (`ofs=0`) | **True board current** | CR2450 life (527 mAh) | Notes |
|---|---:|---:|---:|---|
| **Power Saving OFF** (`rail_off = 0`, `rail=hold`) | `900.1 µA` (sd `1.0 µA`) | **`884 µA`** | ~24.8 d | Matches `3DEA`'s real CR2450 death (**24.0 d** on `1.1.0-54`) |
| **Power Saving ON** (`rail_off = 1`, `rail=off`) | `566.5 µA` (sd `1.0 µA`) | **`550 µA`** | ~39.9 d | `−334 µA` (`−38%`): matches `3.332 V / 10 kΩ = 333 µA` `PA5` pull-up + ~10 µA rail loads |
| **+ `PB1` (`CS_NFC`) fix** (`pwr.c`, Hi-Z input) | `527.0 µA` | **`511 µA`** | ~43.0 d | `−39.5 µA`: eliminates fight against ~84 kΩ external pull-up on `CS_NFC` |
| **Target** (stock 3–5 yr CR2450) | — | **`5–12 µA`** | 3–5+ yr | **`~500 µA` mystery floor remains** (see §4) |

### Active Check-in Profile (Matches Earlier Power Audit Within ~1%)
- **Duration:** `36.1–36.2 ms` total in both rail modes (`~10 ms` wake + `frc_calibrate(8)` + ADC @ `4.3 mA`, `~11 ms` radio wake + settle @ `15.2 mA`, `~5 ms` 15 dBm TX [clipped at 32 mA PGA ceiling on 10 Ω shunt], `~8 ms` Standby + FULLRX RSP wait @ `11.6 mA`, `~2 ms` radio deep sleep).
- **Net charge per idle poll:** `~531–540 µAs` raw → **`~702–711 µAs`** correcting for the unclipped ~55 mA TX crest (**`2.34 µA`** average at 300 s polls, matching `Documentation/power-audit-2026-12-12.md`'s `~700 µAs`).
- **Config commands (`SM_OP_SET_POLL`):** hold `FULLRX` open for the full `2,042 ms` listen window (`~24 mAs`).

---

## 2. Diagnostic Sweeps on `5F6C` (OTA + Hubble)

### Sweep #1 & Sweep #2 — GPIO, Standby, Radio, and Flash Isolation
| Test condition | Raw Hubble | True current | Delta vs `rail=off` | Conclusion |
|---|---:|---:|---:|---|
| Baseline (`rail_off = 1`, stock `pwr.c`) | `566.5 µA` | `550.5 µA` | `0 µA` | Reference |
| **`PB1` (`CS_NFC`) Hi-Z or HIGH** | `527.0 µA` | **`511.0 µA`** | **`−39.5 µA`** | **Bug fixed in `jupiter/europa/src/pwr.c`** (`~84 kΩ` external pull-up) |
| All 16 other GPIOs (`PA0/1/2`, `PB0/2–7`, `PC0–4`) Hi-Z | `527.0 µA` | `511.0 µA` | `−39.5 µA` | No other external GPIO fighting a pull resistor |
| `MCU Standby` + `AXRADIO_MODE_OFF` (`PWRMODE=0x00`) | `846.5 µA` | `830.5 µA` | `+280.0 µA` (`+319.5 µA` vs PB1-fixed) | Proves MCU **is** entering true Sleep (`85 µA` IVSUP + `210 µA` FRC + timers ≈ `319 µA`) |
| SPI flash `0xB9` DPD (with `CS_FLASH`/`CS_NFC` HIGH) | `527.5 µA` | `511.5 µA` | `−39.0 µA` | Flash DPD already works (`0 µA` extra delta) |
| `DIRR = 0x01; PORTR = 0x01` override | `597.5 µA` | `581.5 µA` | `+31.0 µA` (`+70.5 µA` vs libmf) | Worse than libmf `ax5043_enter_deepsleep()` `PORTR` state |

### Sweep #3 — Boot-Stage & Oscillator Bisection
| Step | Condition | Raw Hubble | True current | Conclusion |
|---|---|---:|---:|---|
| **Step 0** (`t = 0..5.9 s`) | Right after `shelfhw_init()` + `pwr_init()` + `PB1` Hi-Z + `AX5043` Deep Sleep — **before** `shelf_id_boot()`, `shelf_cfg_boot()`, `extflash`, `epd`, `nfc`, and `sl_init()` | `527.0 µA` | **`511.0 µA`** | `extflash`, `epd`, `nfc`, and `sl_init()` are **100% innocent** |
| **Step 1** (`t = 5.9 s+`) | Forced `turn_off_xosc()` (both `ANALOGA=0x1B` and `0x18`) + `OSCFORCERUN = 0x00` | `527–529 µA` | **`511–513 µA`** | `XOSC` and `LPXOSC` are **100% innocent** |

> **AX8052 hardware quirk found in Sweep #3 Step 1:** Clearing `OSCFORCERUN` bit 3 (`LPXOSC FRUN`) stops `wtimer0` (running on `LPXOSC`, `SHELF_WAKE_LPXOSC=1`) from waking the MCU out of `enter_sleep_cont()`. Never clear `OSCFORCERUN` bit 3 when `wtimer0` uses `LPXOSC`. (`5F6C` remained parked in Step 1 Sleep at `529 µA` after this test and requires a wired serial/AXSDB flash to recover.)

---

## 3. Firmware Fix Applied
- **[ShelfKit-Firmware/jupiter/europa/src/pwr.c](../ShelfKit-Firmware/jupiter/europa/src/pwr.c):**
  - `pwr_park_rail_pins()` now leaves `PB1` (`CS_NFC`) as a Hi-Z input without pull-up (`DIRB &= ~0x06`) instead of driving it LOW against its external ~84 kΩ pull-up (**saves `39.5 µA`** in `rail_off = 1` mode).
  - `pwr_on()` restores `DIRB |= 0x02` when driving `PB1` HIGH before SPI transactions.
  - Verified clean build (`42,644 / 42,992 B`, 348 B free in OTA window).

---

## 4. Remaining `511 µA` Floor — Next Investigation Steps

Because `3DEA` also drained a CR2450 in 24.0 days on `1.1.0-54` (`~884 µA`) while stock SES-imagotag firmware lasts 3–5 years (`< 12 µA`) on the exact same UU340 hardware, the remaining `511 µA` (`~6.5 kΩ` @ `3.33 V`) is **board-wide and software-controllable**. Only **3 untested suspects** remain:

1. **`AX5043` `PINFUNCSYSCLK = 0x01` (QFN-40 Pin 12 `SYSCLK`):** `libmf`'s `ax5043_enter_deepsleep()` unconditionally writes `AX5043_REG_PINFUNCSYSCLK = 0x01` (output HIGH), overwriting Sweep #2 Step 3's `0x00` write. Test `PINFUNCSYSCLK = 0x00` (LOW) and `0x02` (Hi-Z) *after* or *inside* deep-sleep entry.
2. **`PA5` (`U4`) Hi-Z / `ANALOGA` (`DIRA &= ~0x20`):** Sweep #3 Step 2 never ran because Step 1 halted `wtimer0`. Test releasing `PA5` to analog/digital input instead of driving it HIGH.
3. **AX8052 `enter_deepsleep()` (`PCON = 0x03`, `100 nA` spec) vs `enter_sleep_cont()` (`PCON = 0x0E`):** Immediately splits MCU-internal draw (XRAM/sleep path/clocks) from AX5043/external PCB draw.

*(When testing over wire via AXSDB or serial bootloader, recover `5F6C` first and keep `OSCFORCERUN |= 0x08` intact so `wtimer0` keeps waking cleanly.)*

Follow-up: [power-study-hubble-2026-12-18.md](power-study-hubble-2026-12-18.md) tested the remaining suspects on the board; none of them moves the floor.
