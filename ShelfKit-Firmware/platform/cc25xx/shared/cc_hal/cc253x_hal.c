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
 * - the host link is the USB CDC serial port (usb_cdc.c) and USART0 on P0_2 / P0_3, together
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

/* ── the side pins: USART0, alternative 1 ───────────────────────────────
 *
 * There is no flow control on the pins, so the receive ring holds more than the longest
 * command (a 16-frame B line, about 1100 characters): the host waits for its answer before it
 * sends the next one, and the radio may keep the main loop busy for that long. */

#define PINS_RX         2048u           /* a power of two */
#define PINS_BAUD_M     216             /* 32 MHz: 115234 baud with E = 11, 460938 with E = 13 */
#define PINS_E_115200   11
#define PINS_E_460800   13

static volatile uint8_t __xdata prx[PINS_RX];
static volatile uint16_t __xdata prx_head;      /* written by the ISR */
static uint16_t __xdata prx_tail;
static volatile uint8_t __xdata prx_drop;
static volatile uint8_t __xdata ptx[256];
static volatile uint8_t __xdata ptx_head, ptx_tail;
static volatile uint8_t __xdata ptx_idle;
static uint8_t __xdata pins_used;               /* a whole line came in on the pins */

#define SRC_NONE    0
#define SRC_USB     1
#define SRC_PINS    2
#define SRC_QUIET_MS 50
static uint8_t __xdata src;                     /* which link the line being read comes from */
static uint8_t __xdata src_last;
static uint16_t __xdata src_ms;

void cc_urx0_isr(void) __interrupt(URX0_VECTOR)
{
    uint8_t bad = U0CSR & 0x18;         /* framing or parity error, cleared by this read */
    uint8_t c = U0DBUF;
    uint16_t next = (prx_head + 1u) & (PINS_RX - 1u);

    URX0IF = 0;
    if (bad)
        return;                         /* a loose wire or another speed */
    if (next == prx_tail) {
        prx_drop++;
        return;
    }
    prx[prx_head] = c;
    prx_head = next;
}

void cc_utx0_isr(void) __interrupt(UTX0_VECTOR)
{
    UTX0IF = 0;
    if (ptx_tail != ptx_head) {
        U0DBUF = ptx[ptx_tail];
        ptx_tail++;
    } else {
        ptx_idle = 1;
    }
}

static void pins_init(void)
{
    PERCFG &= (uint8_t)~0x01;           /* USART0 on alternative 1: RX P0_2, TX P0_3 */
    P0SEL |= 0x0C;
    P0INP &= (uint8_t)~0x0C;            /* pulled up, so an open pin reads as a quiet line */
    P2INP &= (uint8_t)~0x20;
    U0BAUD = PINS_BAUD_M;
    U0GCR = PINS_E_115200;
    U0UCR = 0x82;                       /* FLUSH, 8N1 */
    U0CSR = 0xC0;                       /* UART mode, receiver on */
    prx_head = prx_tail = 0;
    ptx_head = ptx_tail = 0;
    ptx_idle = 1;
    URX0IF = 0;
    UTX0IF = 0;
    URX0IE = 1;
    IEN2 |= 0x04;                       /* UTX0IE */
}

static uint8_t pins_waiting(void)
{
    uint8_t any;

    URX0IE = 0;                         /* the ISR writes both halves of prx_head */
    any = prx_head != prx_tail;
    URX0IE = 1;
    return any;
}

static int16_t pins_getc(void)
{
    uint8_t c;

    if (!pins_waiting())
        return -1;
    c = prx[prx_tail];
    URX0IE = 0;
    prx_tail = (prx_tail + 1u) & (PINS_RX - 1u);
    URX0IE = 1;
    return c;
}

static void pins_putc(uint8_t c)
{
    uint16_t t0;

    if ((uint8_t)(ptx_head + 1) == ptx_tail) {
        if (!pins_used)
            return;                     /* nobody there: never hold up USB or the radio */
        t0 = cc_ms();
        while ((uint8_t)(ptx_head + 1) == ptx_tail) {
            usb_cdc_poll();
            if ((uint16_t)(cc_ms() - t0) > 20)
                return;
        }
    }
    ptx[ptx_head] = c;
    IEN2 &= (uint8_t)~0x04;
    ptx_head++;
    if (ptx_idle) {
        ptx_idle = 0;
        U0DBUF = ptx[ptx_tail];
        ptx_tail++;
    }
    IEN2 |= 0x04;
}

void cc_pins_puts(const char *s)
{
    while (*s)
        pins_putc((uint8_t)*s++);
}

void cc_pins_baud(uint8_t fast)
{
    uint16_t t0 = cc_ms();

    while ((!ptx_idle || (U0CSR & 0x01)) && (uint16_t)(cc_ms() - t0) < 50)
        usb_cdc_poll();
    cc_delay_ms(1);                     /* the stop bit of the last byte */
    U0GCR = fast ? PINS_E_460800 : PINS_E_115200;
    U0UCR = 0x82;
}

/* ── both links as one ──────────────────────────────────────────────────── */

void cc_uart_init(void)
{
    pins_init();
    usb_cdc_init();
}

/* A line is taken from one link until its '\n', so two hosts cannot mix their commands. */
int16_t host_rx_getc(void)
{
    int16_t c = -1;
    uint8_t from = src;

    usb_cdc_poll();
    if (src != SRC_PINS) {
        c = usb_cdc_getc();
        from = SRC_USB;
    }
    if (c < 0 && src != SRC_USB) {
        c = pins_getc();
        from = SRC_PINS;
    }
    if (c >= 0) {
        src_last = from;
        src = (c == '\n') ? SRC_NONE : from;
        src_ms = cc_ms();
        if (c == '\n' && from == SRC_PINS)
            pins_used = 1;
        return c;
    }
    if (src != SRC_NONE && (uint16_t)(cc_ms() - src_ms) > SRC_QUIET_MS
        && (src == SRC_USB ? pins_waiting() : usb_cdc_waiting())) {
        src = SRC_NONE;
        return HOST_DROP_LINE;
    }
    return -1;
}

uint8_t cc_host_on_pins(void)
{
    return src_last == SRC_PINS;
}

uint8_t host_rx_overruns(void)
{
    return prx_drop;                    /* the pins; on USB the host waits instead */
}

void cc_uart_putc(char c)
{
    usb_cdc_putc((uint8_t)c);
    pins_putc((uint8_t)c);
}

uint16_t cc_random(void)
{
    ADCCON1 = (uint8_t)((ADCCON1 & ~0x0C) | 0x04);
    while (ADCCON1 & 0x0C)
        ;
    return (uint16_t)(((uint16_t)RNDH << 8) | RNDL) ^ cc_ms();
}
