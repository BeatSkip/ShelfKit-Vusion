/**
 * @file pm.h
 * @brief Sleeping between check-ins: CC2510 power mode 2 on the 32.768 kHz sleep timer
 */

#ifndef PM_H
#define PM_H

#include <stdint.h>
#include "cc_hal.h"

/* Starts the 32.768 kHz crystal (P2_3/P2_4). Takes ~0.5 s. */
void pm_init(void);

/* Sleeps `seconds` (1..65535) in PM2 with the radio off and returns the seconds slept.
 * The radio registers that PM2 loses are restored by the caller (cc_rf_init). */
uint16_t tag_sleep_s(uint16_t seconds);

/* Sleep timer ISR: the prototype must be visible in main.c (SDCC vector table) */
void pm_st_isr(void) __interrupt(ST_VECTOR);

#endif /* PM_H */
