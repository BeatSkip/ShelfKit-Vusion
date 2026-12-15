/**
 * @file timebase.c
 * @brief 24 MHz internal clock and zero-drift Timer 2 1 ms / 1 us monotonic timebase
 *
 * Timer 2 runs in 16-bit auto-reload mode from Fsys/12 = 2.000 MHz (0.5 us per tick).
 * Reload value = 65536 - 2000 = 0xF830 -> exact 1.000 ms period with hardware reload,
 * so reading (TH2:TL2 - 0xF830) >> 1 yields exact sub-millisecond microseconds (0..999).
 */

#include "timebase.h"

#define TMR2_RELOAD     ((uint16_t)(65536u - 2000u))    /* 0xF830 = 2000 ticks @ 2 MHz = 1 ms */
#define TMR2_RELOAD_H   ((uint8_t)(TMR2_RELOAD >> 8))
#define TMR2_RELOAD_L   ((uint8_t)(TMR2_RELOAD & 0xFF))

static volatile uint32_t __data g_ms = 0;

void tmr2_isr(void) __interrupt(INT_NO_TMR2)
{
    TF2 = 0;
    g_ms++;
}

void timebase_init(void)
{
    /* Switch internal PLL divider to Fsys = 24 MHz (USB runs at 48 MHz from the same PLL) */
    SAFE_MOD = 0x55;
    SAFE_MOD = 0xAA;
    CLOCK_CFG = (CLOCK_CFG & (uint8_t)~MASK_SYS_CK_SEL) | SYS_CK_24MHZ;
    SAFE_MOD = 0x00;

    /* Timer 2: 16-bit auto-reload, internal clock Fsys/12 = 2 MHz */
    TR2 = 0;
    T2CON = 0x00;
    T2MOD &= (uint8_t)~bT2_CLK;

    RCAP2H = TMR2_RELOAD_H;
    RCAP2L = TMR2_RELOAD_L;
    TH2 = TMR2_RELOAD_H;
    TL2 = TMR2_RELOAD_L;

    g_ms = 0;
    TF2 = 0;
    ET2 = 1;
    TR2 = 1;
}

uint32_t millis(void)
{
    uint32_t v;
    ET2 = 0;
    v = g_ms;
    ET2 = 1;
    return v;
}

void timebase_now(timestamp_t __xdata *out)
{
    uint32_t m;
    uint8_t hi, lo, hi2;
    uint16_t ticks;

    /* Snapshot g_ms and TH2:TL2 coherently with Timer 2 interrupt masked */
    ET2 = 0;
    m = g_ms;
    do {
        hi = TH2;
        lo = TL2;
        hi2 = TH2;
    } while (hi != hi2);
    if (TF2) {
        /* Overflow happened after masking ET2; advance ms and re-read counter */
        m++;
        hi = TH2;
        lo = TL2;
    }
    ET2 = 1;

    ticks = (((uint16_t)hi << 8) | lo) - TMR2_RELOAD;
    if (ticks >= 2000u) {
        ticks = 1999u;
    }
    out->ms = m;
    out->us = ticks >> 1;   /* 2 ticks per microsecond */
}

void delay_us(uint16_t us)
{
    /* Calibrated busy-wait for Fsys = 24 MHz (E8051 core: ~1 cycle/op for simple ops).
     * Used for I2C bit-banging and short waits; accurate enough for <=400 kHz I2C. */
    while (us--) {
        __asm
            nop
            nop
            nop
            nop
            nop
            nop
            nop
            nop
            nop
            nop
            nop
            nop
        __endasm;
    }
}

void delay_ms(uint16_t ms)
{
    uint32_t start = millis();
    while ((uint32_t)(millis() - start) < (uint32_t)ms) {
        /* spin */
    }
}
