/**
 * @file cc_hal.c
 * @brief CC2510 clock, millisecond timer, host UART and log helpers, see cc_hal.h
 *
 * Register use follows the CC2510Fx/CC2511Fx datasheet (SWRS055):
 * - SLEEP.OSC_PD / XOSC_STB and CLKCON.OSC: the crystal start-up sequence of section 13.1
 * - Timer 1 in modulo mode (T1CTL.MODE = 10) counting 0..T1CC0 at 26 MHz / 128, so one
 *   period of 203 ticks is 0.99938 ms; the overflow interrupt adds one to the counter
 * - USART in UART mode (UxCSR.MODE = 1), 8N1, low start bit, high stop bit (UxUCR = 0x02)
 */

#include "cc_hal.h"

#define T1_TICKS_PER_MS 203u            /* 26 MHz / 128 = 203125 Hz */

static volatile uint16_t ms_now;

static volatile uint8_t __xdata rx_ring[256];
static volatile uint8_t rx_head;        /* written by the ISR */
static volatile uint8_t rx_tail;        /* written by the main loop */
static volatile uint8_t rx_drop;

void cc_clock_init(void)
{
    SLEEP &= (uint8_t)~0x04;            /* OSC_PD = 0: both oscillators on */
    while (!(SLEEP & 0x40))             /* XOSC_STB: the 26 MHz crystal is stable */
        ;
    CLKCON = (uint8_t)(CLKCON & 0x80);  /* OSC = 0 (crystal), TICKSPD = CLKSPD = 26 MHz */
    while (CLKCON & 0x40)
        ;
    SLEEP |= 0x04;                      /* the RC oscillator is no longer needed */
}

/* ── millisecond counter ───────────────────────────────────────────────── */

void cc_timer_init(void)
{
    T1CTL = 0x00;                       /* stop */
    /* Channel 0 compare interrupt, not the overflow one: on the CC2531 (the same Timer 1)
     * the overflow interrupt never fired in modulo mode and every delay hung; the compare
     * event at T1CC0 is the same moment in that mode. */
    T1CCTL0 = 0x44;                     /* IM = 1, MODE = compare */
    T1CCTL1 = 0;
    T1CCTL2 = 0;
    T1CC0L = (uint8_t)(T1_TICKS_PER_MS - 1);
    T1CC0H = 0;
    T1CNTL = 0;                         /* any write clears the counter */
    TIMIF &= (uint8_t)~0x40;            /* OVFIM off: one interrupt per period */
    T1CTL = 0x0E;                       /* DIV = 128, MODE = modulo */
    T1IF = 0;
    T1IE = 1;
    EA = 1;
}

void cc_t1_isr(void) __interrupt(T1_VECTOR)
{
    T1CTL = (uint8_t)((T1CTL & 0x0F) | 0xC0);  /* CH0IF = OVFIF = 0; CH1IF/CH2IF get 1 = no change */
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
        ;
}

/* Times off Timer 1's own count (0..202, 4.92 us a tick), so it does not depend on how
 * fast the compiler made a loop. Good for 5 us and up. */
void cc_delay_us(uint16_t us)
{
    uint16_t need = (uint16_t)(((uint32_t)us * T1_TICKS_PER_MS + 999u) / 1000u);
    uint8_t last = T1CNTL, now;

    (void)T1CNTH;                       /* reading L latches H; keep the pair consistent */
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

/* ── host UART ─────────────────────────────────────────────────────────── */

#if defined(CC_LOG_SOFT_PIN)

#define SOFT_PORT   (CC_LOG_SOFT_PIN >> 4)
#define SOFT_MASK   (1u << (CC_LOG_SOFT_PIN & 7))

static void soft_level(uint8_t v)
{
#if SOFT_PORT == 0
    if (v) P0 |= SOFT_MASK; else P0 &= (uint8_t)~SOFT_MASK;
#elif SOFT_PORT == 1
    if (v) P1 |= SOFT_MASK; else P1 &= (uint8_t)~SOFT_MASK;
#else
    if (v) P2 |= SOFT_MASK; else P2 &= (uint8_t)~SOFT_MASK;
#endif
}

void cc_uart_init(void)
{
    soft_level(1);
#if SOFT_PORT == 0
    P0SEL &= (uint8_t)~SOFT_MASK; P0DIR |= SOFT_MASK;
#elif SOFT_PORT == 1
    P1SEL &= (uint8_t)~SOFT_MASK; P1DIR |= SOFT_MASK;
#else
    /* P2SEL has bits for P2_0 / P2_3 / P2_4 only (bit 0 / 1 / 2) */
#if (CC_LOG_SOFT_PIN & 7) == 0
    P2SEL &= (uint8_t)~0x01;
#elif (CC_LOG_SOFT_PIN & 7) == 3
    P2SEL &= (uint8_t)~0x02;
#elif (CC_LOG_SOFT_PIN & 7) == 4
    P2SEL &= (uint8_t)~0x04;
#endif
    P2DIR |= SOFT_MASK;
#endif
    T3CTL = 0x50;               /* DIV = 4 (6.5 MHz), START, free-running */
}

int16_t host_rx_getc(void)
{
    return -1;
}

uint8_t host_rx_overruns(void)
{
    return 0;
}

/* One bit is 6.5 MHz / 115200 = 56.42 Timer 3 ticks; the edges are placed at
 * round(k * 56.42) from the start bit so the error never adds up. */
void cc_uart_putc(char c)
{
    static const uint16_t __code edge[11] = {0, 56, 113, 169, 226, 282, 339, 395, 451, 508, 564};
    uint16_t frame = (uint16_t)(((uint16_t)(uint8_t)c << 1) | 0x200);
    uint16_t el = 0;
    uint8_t last, now, k, ea = EA;

    EA = 0;
    last = T3CNT;
    for (k = 0; k < 10; k++) {
        soft_level((uint8_t)(frame & 1));
        frame >>= 1;
        while (el < edge[k + 1]) {
            now = T3CNT;
            el += (uint8_t)(now - last);
            last = now;
        }
    }
    EA = ea;
}

#else /* hardware USART */

#if CC_UART == 0
#define UxCSR   U0CSR
#define UxDBUF  U0DBUF
#define UxBAUD  U0BAUD
#define UxGCR   U0GCR
#define UxUCR   U0UCR
#define UTXxIF  UTX0IF
#define URXxIF  URX0IF
#define URXxIE  URX0IE
#else
#define UxCSR   U1CSR
#define UxDBUF  U1DBUF
#define UxBAUD  U1BAUD
#define UxGCR   U1GCR
#define UxUCR   U1UCR
#define UTXxIF  UTX1IF
#define URXxIF  URX1IF
#define URXxIE  URX1IE
#endif

void cc_uart_init(void)
{
#if CC_UART == 0
    PERCFG &= (uint8_t)~0x01;           /* U0CFG = alt. 1: RX P0_2, TX P0_3 */
    P0SEL |= 0x0C;
    P0DIR |= 0x08;
#else
    PERCFG |= 0x02;                     /* U1CFG = alt. 2: TX P1_6, RX P1_7 */
    P1SEL |= 0xC0;
    P1DIR |= 0x40;
#endif
    UxBAUD = CC_UART_BAUD_M;
    UxGCR = CC_UART_BAUD_E;             /* CPOL/CPHA unused in UART mode, LSB first */
    UxUCR = 0x82;                       /* FLUSH, 8 bit, no parity, 1 high stop bit, low start */
    UxCSR = 0xC0;                       /* UART mode, receiver enabled */
    rx_head = rx_tail = 0;
    URXxIF = 0;
    UTXxIF = 0;
    URXxIE = 1;
    EA = 1;
}

#if CC_UART == 0
void cc_urx_isr(void) __interrupt(URX0_VECTOR)
#else
void cc_urx_isr(void) __interrupt(URX1_VECTOR)
#endif
{
    uint8_t c = UxDBUF;
    uint8_t next = (uint8_t)(rx_head + 1);

    URXxIF = 0;
    if (next == rx_tail) {
        rx_drop++;
        return;
    }
    rx_ring[rx_head] = c;
    rx_head = next;
}

int16_t host_rx_getc(void)
{
    uint8_t c;

    if (rx_tail == rx_head)
        return -1;
    c = rx_ring[rx_tail];
    rx_tail++;
    return c;
}

uint8_t host_rx_overruns(void)
{
    return rx_drop;
}

void cc_uart_putc(char c)
{
    UTXxIF = 0;
    UxDBUF = (uint8_t)c;
    while (!UTXxIF)
        ;
}

#endif /* CC_LOG_SOFT_PIN */

/* ── random ────────────────────────────────────────────────────────────── */

/* The CC2510's LFSR (RNDH:RNDL), clocked once per call with ADCCON1.RCTRL = 01, and the
 * millisecond counter mixed in so two boards that boot together drift apart. */
uint16_t cc_random(void)
{
    ADCCON1 = (uint8_t)((ADCCON1 & ~0x0C) | 0x04);  /* RCTRL = 01: clock the LFSR once */
    while (ADCCON1 & 0x0C)
        ;
    return (uint16_t)(((uint16_t)RNDH << 8) | RNDL) ^ cc_ms();
}
