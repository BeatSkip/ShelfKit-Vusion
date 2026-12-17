/**
 * @file pm.h
 * @brief BURTC 1024 Hz monotonic timer and EM1/EM2 low-power sleep for Ganymede
 */

#ifndef PM_H
#define PM_H

#include <stdint.h>

/* Starts BURTC on LFRCO at 1024 Hz (runs continuously across EM0, EM1 and EM2). */
void     pm_init(void);

/* Monotonic milliseconds since pm_init() (derived from BURTC->CNT). */
uint32_t pm_ms(void);

/* Sleeps for `seconds` seconds (wakes on BURTC compare interrupt).
 * Restores HFXO 38.4 MHz SYSCLK on wakeup. Returns elapsed seconds. */
uint32_t pm_sleep_s(uint16_t seconds);

#if SHELF_PORTABLE
/* The same for a number of milliseconds (up to 65 s). Returns elapsed milliseconds. */
uint32_t pm_sleep_ms(uint16_t ms);
#endif

/* Triggers a clean Cortex-M33 system reset. */
void     pm_chip_reset(void);

#endif /* PM_H */
