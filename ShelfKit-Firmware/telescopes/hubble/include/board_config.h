/**
 * @file board_config.h
 * @brief Pin assignments and measurement defaults for the CH552T + INA219 power meter
 *
 * All pins are chosen for the WCH CH552T (TSSOP-20) package without conflicting with
 * USB (P3.6 UDP / P3.7 UDM), UART0 (P3.0 / P3.1), or optional crystal pins (P1.2 / P1.3).
 *
 *   Pin  2  P1.4   D0 digital marker input (wire to a DUT GPIO / LED / radio state pin)
 *   Pin  3  P1.5   D1 digital marker input (optional second DUT event line)
 *   Pin  4  P1.6   I2C SDA (open-drain, external pull-up on INA219 board)
 *   Pin  5  P1.7   I2C SCL (open-drain, external pull-up on INA219 board)
 *   Pin 12  P3.4   Status LED (active-low on most CH552T breakouts; flip LED_ACTIVE_LOW if not)
 *   Pin 14  P3.6   USB D+ (UDP)
 *   Pin 15  P3.7   USB D- (UDM)
 */

#ifndef BOARD_CONFIG_H
#define BOARD_CONFIG_H

#include "ch552.h"

/* ── I2C pins (open-drain bit-banged master) ──────────────────────────── */

#define I2C_SDA_PIN         P1_6
#define I2C_SCL_PIN         P1_7
#define I2C_SDA_BIT         (1u << 6)
#define I2C_SCL_BIT         (1u << 7)

/* ── Optional digital marker inputs (sampled with every INA219 reading) ─ */

#define MARKER_D0_PIN       P1_4
#define MARKER_D1_PIN       P1_5
#define MARKER_D0_BIT       (1u << 4)
#define MARKER_D1_BIT       (1u << 5)

/* ── Status LED ───────────────────────────────────────────────────────── */

#define LED_PIN             P3_4
#define LED_BIT             (1u << 4)
#define LED_ACTIVE_LOW      1       /* 1: pin low turns LED on; 0: active-high */

#if LED_ACTIVE_LOW
#define LED_ON()            (LED_PIN = 0)
#define LED_OFF()           (LED_PIN = 1)
#else
#define LED_ON()            (LED_PIN = 1)
#define LED_OFF()           (LED_PIN = 0)
#endif

/* ── USB identifiers ──────────────────────────────────────────────────── */

#ifndef USB_VID
#define USB_VID             0xCAFE  /* bench/development VID (matches probes/voyager) */
#endif
#ifndef USB_PID
#define USB_PID             0x4013  /* ShelfKit power meter (RP2350 hub is 0x4012) */
#endif

/* ── INA219 defaults (all changeable at runtime over USB CDC) ─────────── */

/* Standard GY-219 / Adafruit INA219 breakout: A0=GND, A1=GND -> 7-bit address 0x40 */
#ifndef INA219_DEFAULT_ADDR
#define INA219_DEFAULT_ADDR 0x40
#endif

/* Default shunt resistance in milliohms: 10000 mOhm (10 Ohm = 1.0 uA/LSB on Hubble).
 * Change at runtime with "R <mohm>", e.g. "R 4700" for 4.7 Ohm or "R 1000" for 1 Ohm. */
#ifndef INA219_DEFAULT_SHUNT_MOHM
#define INA219_DEFAULT_SHUNT_MOHM 10000UL
#endif

/* Default streaming period in milliseconds when "S" is sent without an argument.
 * "S 0" streams every fresh INA219 conversion (as fast as CNVR asserts). */
#ifndef DEFAULT_STREAM_PERIOD_MS
#define DEFAULT_STREAM_PERIOD_MS  10u
#endif

#endif /* BOARD_CONFIG_H */
