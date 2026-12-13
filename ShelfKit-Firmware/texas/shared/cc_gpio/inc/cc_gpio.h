/**
 * @file cc_gpio.h
 * @brief Pins by number at run time, for drivers whose pins are not fixed at compile time
 *
 * A pin is (port << 4) | bit: 0x00 = P0_0, 0x17 = P1_7, 0x20 = P2_0. CC_PIN_NONE = no pin.
 *
 * Pulls on the CC2510 are per pin on/off (PxINP) but the direction is per PORT
 * (P2INP.PDUPx), and P1_0 / P1_1 have no pull at all. cc_gpio_input() therefore takes the
 * pull for the whole port of that pin.
 */

#ifndef CC_GPIO_H
#define CC_GPIO_H

#include <stdint.h>

#define CC_PIN(port, bit)   ((uint8_t)(((port) << 4) | (bit)))
#define CC_PIN_NONE         0xFF

#define CC_PULL_NONE        0
#define CC_PULL_UP          1
#define CC_PULL_DOWN        2

void cc_gpio_out(uint8_t pin, uint8_t level);
void cc_gpio_set(uint8_t pin, uint8_t level);      /* level only, pin already an output */
void cc_gpio_input(uint8_t pin, uint8_t pull);
uint8_t cc_gpio_read(uint8_t pin);
void cc_gpio_port_pull(uint8_t port, uint8_t up);  /* direction for every pulled pin of a port */
void cc_gpio_log_name(uint8_t pin);                 /* "P1_5" on the log */

#endif /* CC_GPIO_H */
