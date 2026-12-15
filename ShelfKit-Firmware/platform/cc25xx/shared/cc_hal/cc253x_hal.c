/**
 * @file cc253x_hal.c
 * @brief cc_hal.h for the CC2530 / CC2531 (build with -DCC253X instead of cc_hal.c)
 *
 * Register use follows the CC253x User's Guide (SWRU191):
 * - CLKCONCMD = 0x80: 32 MHz crystal, CPU and timer ticks at 32 MHz, 32 kHz from the RC
 *   oscillator; CLKCONSTA reads back the same value once the switch is done
 * - Timer 1 in modulo mode at 32 MHz / 128 = 250 kHz, 250 ticks = exactly 1 ms. The tick
 *   interrupt is the channel 0 compare (CH0IF), as Contiki's cc253x port uses a compare
 *   channel: the overflow flag alone never interrupted on a real CC2531. On the 253x the
 *   flags live in T1STAT (R/W0), not in T1CTL as on the CC2510
 * - the host "UART" is the USB CDC serial port, see usb_cdc.c
 */

#include "cc_hal.h"
#include "usb_cdc.h"

#define T1_TICKS_PER_MS 250u

static volatile uint16_t ms_now;

void cc_clock_init(void)
{
    SLEEPCMD &= (uint8_t)~0x04;         /* OSC_PD = 0: both oscillators on (as TI's HAL) */
    while (!(SLEEPSTA & 0x40))          /* XOSC_STB */
        ;
    CLKCONCMD = 0x80;
    while (CLKCONSTA != 0x80)
        ;
    SLEEPCMD |= 0x04;                   /* power the unused 16 MHz RC down again */
}

void cc_timer_init(void)
{
    T1CTL = 0x00;
    T1CCTL0 = 0x44;                     /* channel 0 compare + IM: CH0IF at T1CC0, once per ms */
    T1CCTL1 = 0;
    T1CCTL2 = 0;
    T1CC0L = (uint8_t)(T1_TICKS_PER_MS - 1);
    T1CC0H = 0;
    T1CNTL = 0;
    T1STAT = 0;
    TIMIF &= (uint8_t)~0x40;            /* OVFIM off: tick on the channel 0 compare instead */
    T1CTL = 0x0E;                       /* DIV = 128, modulo */
    T1IF = 0;
    T1IE = 1;
    EA = 1;
}

void cc_t1_isr(void) __interrupt(T1_VECTOR)
{
    T1STAT = 0;                         /* R/W0: clear CH0IF (and anything else) */
    T1IF = 0;
    ms_now++;
}

uint16_t cc_ms(void)
{
    uint16_t v;

    T1IE = 0;
    v = ms_now;
    T1IE = 1;
    return v;
}

void cc_delay_ms(uint16_t ms)
{
    uint16_t t0 = cc_ms();

    while ((uint16_t)(cc_ms() - t0) < ms)
        usb_cdc_poll();                 /* a host request must not wait for a delay */
}

void cc_delay_us(uint16_t us)
{
    uint16_t need = (uint16_t)(((uint32_t)us * T1_TICKS_PER_MS + 999u) / 1000u);
    uint8_t last = T1CNTL, now;

    (void)T1CNTH;
    while (need) {
        now = T1CNTL;
        (void)T1CNTH;
        if (now != last) {
            uint8_t step = (now > last) ? (uint8_t)(now - last)
                                        : (uint8_t)(T1_TICKS_PER_MS - last + now);
            last = now;
            if (step >= need)
                break;
            need -= step;
        }
    }
}

void cc_uart_init(void)
{
    usb_cdc_init();
}

int16_t host_rx_getc(void)
{
    usb_cdc_poll();
    return usb_cdc_getc();
}

uint8_t host_rx_overruns(void)
{
    return 0;                           /* USB flow control: the host waits instead */
}

void cc_uart_putc(char c)
{
    usb_cdc_putc((uint8_t)c);
}

uint16_t cc_random(void)
{
    ADCCON1 = (uint8_t)((ADCCON1 & ~0x0C) | 0x04);
    while (ADCCON1 & 0x0C)
        ;
    return (uint16_t)(((uint16_t)RNDH << 8) | RNDL) ^ cc_ms();
}
