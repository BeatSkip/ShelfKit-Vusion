/**
 * @file timebase.h
 * @brief 24 MHz internal PLL clock setup and Timer 2 monotonic millisecond/microsecond clock
 */

#ifndef TIMEBASE_H
#define TIMEBASE_H

#include "ch552.h"

typedef struct {
    uint32_t ms;    /* monotonic milliseconds since boot (wraps every ~49.7 days) */
    uint16_t us;    /* fractional microseconds within current millisecond: 0..999 */
} timestamp_t;

void timebase_init(void);
uint32_t millis(void);
void timebase_now(timestamp_t __xdata *out);
void delay_us(uint16_t us);
void delay_ms(uint16_t ms);

/* ISR prototype must be visible in main.c so SDCC emits the vector table jump */
void tmr2_isr(void) __interrupt(INT_NO_TMR2);

#endif /* TIMEBASE_H */
