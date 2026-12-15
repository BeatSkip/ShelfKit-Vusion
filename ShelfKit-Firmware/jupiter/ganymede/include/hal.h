/**
 * @file hal.h
 * @brief Clocks, delays, GPIO, LEDs (+ charge pump) and die temperature for Ganymede
 */

#ifndef HAL_H
#define HAL_H

#include <stdint.h>
#include <stdbool.h>

/* LED color mask bits */
#define LED_GREEN   (1u << 0)
#define LED_RED     (1u << 1)
#define LED_BLUE    (1u << 2)
#define LED_WHITE   (1u << 3)

/* Initialises clocks (tries HFXO 38.4 MHz, falls back to FSRCO 20 MHz), SysTick and GPIO.
 * Returns true if the 38.4 MHz HFXO crystal started and became SYSCLK. */
bool     hal_init(void);
uint32_t hal_sysclk_hz(void);

void     delay_us(uint32_t us);
void     delay_ms(uint32_t ms);

void     gpio_mode(uint8_t port, uint8_t pin, uint32_t mode, uint8_t dout);
void     gpio_set(uint8_t port, uint8_t pin);
void     gpio_clr(uint8_t port, uint8_t pin);
uint8_t  gpio_get(uint8_t port, uint8_t pin);

/* Drive LEDs (mask of LED_*) with the PC07 charge pump at ~5 kHz. mask=0 turns all off. */
void     led_set(uint8_t mask);

/* Die temperature from EMU->TEMP in tenths of a degree C (e.g. 245 = 24.5 C). */
int16_t  hal_temp_dc(void);

/* Supply voltage (AVDD) via IADC0 in millivolts (e.g. 3300 = 3.30 V). */
uint16_t hal_vdd_mv(void);

#endif /* HAL_H */
