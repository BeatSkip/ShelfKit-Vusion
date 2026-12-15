/**
 * @file shelfhw.c
 * @brief Board bring-up shared by the Axsem label and hub firmware
 *
 * The clock and radio-pin sequences follow the AX-RadioLab SLAVE template
 * (WirelessDemo/SLAVE/main.c); the Minikit specifics (LED/button pins, COM0
 * display, whole-port writes) are replaced by read-modify-write accesses that
 * leave the tag's e-paper, NFC and flash pins alone.
 */

#include <ax8052f143.h>
#include <libmf.h>
#include <libmftypes.h>
#include <libmfflash.h>
#include <libmfwtimer.h>
#include <libmfuart.h>
#if !SHELF_HOST_RX_ISR
#include <libmfuart0.h>
#endif
#include "shelfver.h"
#include "shelfboard.h"
#include "axradio.h"
#include "shelf_config.h"   /* the per-target power switches live here */
#include "shelfhw.h"

/* ── interrupt hooks the radio engine calls ──────────────────────────── */

void enable_radio_interrupt_in_mcu_pin(void)
{
    IE_4 = 1;
}

void disable_radio_interrupt_in_mcu_pin(void)
{
    IE_4 = 0;
}

#if SHELF_NFC_POLL
/* ── NFC field detect on PB3 ─────────────────────────────────────────────
 * The FM11's FD output is open drain: pulled low while a reader's field is
 * present, released (and pulled up by the pin's weak pull-up) when it goes away.
 * PB3 is that wire and also the bootloader's BOOT strap, so an attached serial
 * adapter's DTR fights it - test on a battery board.
 *
 * AND9349/D's EXTIRQ register is exactly the right tool and its default pin is
 * PB3: EXTIRQ1PIN = 0 selects Port B.3, EXTIRQ1MODE = 11 selects falling edge.
 * That fires once when the reader arrives, instead of on every level change -
 * the pin-change interrupt used before fired on both edges and could not be
 * acknowledged on this part. */
static uint8_t __xdata nfc_event;
static uint8_t __xdata nfc_armed;      /* waiting for a reader: also arms the wake from sleep */

static void nfc_irq(void) __interrupt(INT_EXTERNAL1)
{
    /* EXTIRQ1 is armed for a falling edge (shelfhw_nfc_arm), so being here is the event. The
     * pin cannot be checked: a phone's pulses are 1-30 ms, and PORTB would be the wrong
     * register anyway - it is the output latch (always 1 for an input with the pull-up),
     * the pin is read from PINB. */
    nfc_event = 1;              /* 1 = the EXTIRQ1 edge interrupt */
    nfc_armed = 0;
    IE &= (uint8_t)~0x04;           /* IE.2 off: one shot until re-armed */
}

void shelfhw_nfc_arm(void)
{
    /* bits 5:4 = 11 (falling edge), bit 6 = 0 (Port B.3) */
    EXTIRQ = (uint8_t)((EXTIRQ & (uint8_t)~0x70) | 0x30);
    nfc_armed = 1;
    IE |= 0x04;                     /* IE.2 = External 1 interrupt */
}

void shelfhw_nfc_disarm(void)
{
    IE &= (uint8_t)~0x04;           /* IE.2 off */
    nfc_armed = 0;                  /* so the idle path no longer watches PB3 either */
    nfc_event = 0;
}

uint8_t shelfhw_nfc_extirq(void)
{
    return EXTIRQ;                  /* what the mode write actually left behind */
}

uint8_t shelfhw_nfc_take(void)
{
    uint8_t e = nfc_event;

    nfc_event = 0;
    return e;
}

uint8_t shelfhw_nfc_level(void)
{
    return (uint8_t)((PINB & 0x08) ? 1 : 0);      /* the pin, not the PORTB latch */
}
#endif

/* Power management interrupt, as in the vendor template: on a brown-out
 * freeze the pins and halt instead of running on a collapsing supply. */
static void pwrmgmt_irq(void) __interrupt(INT_POWERMGMT)
{
    uint8_t pc = PCON;

    if (!(pc & 0x80))
        return;

    GPIOENABLE = 0;
    IE = EIE = E2IE = 0;

    for (;;)
        PCON |= 0x01;
}

/* ── LEDs ─────────────────────────────────────────────────────────────── */

static void led_write(uint8_t led, uint8_t on)
{
    uint8_t level = SHELFHW_LED_ACTIVE_HIGH ? on : (uint8_t)!on;

    switch (led) {
    case SHELFHW_LED_WHITE:
        PORTB = level ? (PORTB | 0x01) : (PORTB & (uint8_t)~0x01);
        break;
    case SHELFHW_LED_BLUE:
        PORTB = level ? (PORTB | 0x80) : (PORTB & (uint8_t)~0x80);
        break;
    case SHELFHW_LED_GREEN:
        PORTB = level ? (PORTB | 0x40) : (PORTB & (uint8_t)~0x40);
        break;
    default:
        PORTC = level ? (PORTC | 0x10) : (PORTC & (uint8_t)~0x10);
        break;
    }
}

void shelfhw_led(uint8_t led, uint8_t on)
{
    led_write(led, on);
}

/* Blocking, self-terminating indication. That is deliberate: the LEDs sit
 * behind the e-paper glass and a lit one warms the panel into a visible blob,
 * so the only safe way to drive them is on, wait, off - a level that some
 * later code forgets to clear is exactly what this file must not allow. */
void shelfhw_led_pulse(uint8_t led, uint16_t ms)
{
    if (!ms)
        ms = 1;                     /* a 0 here would wrap into a 65 s pulse */
    shelfhw_led(led, 1);
    while (ms--)
        delay(1000);                /* libmf delay() is microseconds-ish */
    shelfhw_led(led, 0);
}

void shelfhw_fatal(uint8_t led)
{
    uint16_t i;

    for (;;) {
        shelfhw_led_pulse(led, SHELFHW_LED_PULSE_MS);
        /* Roughly a second of visible off-time. A busy wait on purpose: this
         * is the "flash me again" state, and it must never end up as a lit
         * LED sitting there cooking the panel. */
        for (i = 0; i < 2000; i++)
            delay(1000);
    }
}

/* ── pseudo-random numbers ────────────────────────────────────────────── */

static uint16_t rnd_state;

uint16_t shelfhw_random(void)
{
    uint16_t x = rnd_state ^ (uint16_t)wtimer0_curtime();

    if (!x)
        x = 0xACE1u;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    rnd_state = x;
    return x;
}

/* ── UART0 TX log (register level, avoids the libmf FIFO tables) ─────── */

/* 0 = the UART is never started and every log_* call returns at once. The tag is not
 * wired to a serial adapter in the field, so it prints nothing by default (shelf_config.h):
 * no UART/baud-timer running while awake, and no CPU time spent waiting for characters
 * to leave (~87 us each at 115200, a few hundred per poll cycle). The hub and the
 * Shakedown keep the default 1. */
#ifndef SHELF_LOG_UART
#define SHELF_LOG_UART 1
#endif
/* Tests for a tag that stops polling with the log off: the UART is started as usual but
 * 0 = print always, 1 = never, 2 = print during boot, quiet from shelfhw_log_boot_done() on,
 * 3 = quiet during boot, print from then on. */
#ifndef SHELF_LOG_MUTE
#define SHELF_LOG_MUTE 0
#endif
/* Switches for the two power fixes of 2026-11-13, so comparison images can be built with
 * --define (see Release/compare/README.md). 1 = fixed, 0 = the old behaviour:
 *   SHELF_FIX_XOSC        0 = force the MCU's fast crystal oscillator on (PA0/PA1, no crystal)
 *   SHELF_FIX_UART_SLEEP  0 = leave U0TXIE set after every log character, which blocks Sleep
 *
 * SHELF_FIX_UART_SLEEP: builds 1.1.0-39 and -40 (2026-11-13) with it on stopped polling after
 * the first Sleep. Cause (2026-11-14): Sleep restarts at 0x0000 = the bootloader, which
 * reinitialised everything and never handed back to libmf's resume path. The bootloader now
 * steps aside on a wake (platform/ax8052/bootloader/src/crtstart.asm, needs that bootloader on the tag) and
 * shelfhw_poll() restores clocks and timers after a wake, so it is on again. Build with
 * --define SHELF_FIX_UART_SLEEP=0 for the Standby baseline (build B, about 0.1 mA). */
#ifndef SHELF_FIX_XOSC
#define SHELF_FIX_XOSC 1
#endif
#ifndef SHELF_FIX_UART_SLEEP
#define SHELF_FIX_UART_SLEEP 1
#endif
#if SHELF_LOG_UART
static uint8_t __xdata log_quiet;

void shelfhw_log_boot_done(void)
{
    log_quiet = (uint8_t)(SHELF_LOG_MUTE == 1 || SHELF_LOG_MUTE == 2);
}
#else
void shelfhw_log_boot_done(void) {}
#endif

/* The AX8052 UART has a ONE byte receive buffer, and the hub prints a line for
 * every frame it sends. A host command arriving during that print lost bytes and
 * arrived as "ERR chk" / "ERR len", which is exactly what stalled an image push
 * when another tag polled at the same time. Collect the byte during the wait for
 * the transmitter instead of losing it. */
/* Must hold one whole host line, not just a burst: a batched DATA line is ~537
 * characters (46 ms at 115200), and while the main loop is inside the radio that
 * much can arrive at once. At 64 bytes the line arrived truncated, which is what
 * showed up as "ERR cmd" / "ERR len" on a healthy hub. */
/* Must stay a power of two (the ring uses a mask). One 'B' line for 16 frames is
 * ~939 chars, so 2048 holds a whole line plus a partial one. */
/* P10: a tag never reads host commands (host_rx_getc() is hub-only), so its shelf_config.h
 * shrinks this to a token size and gets 2 KB of XRAM back. */
#if SHELF_HOST_RX_ISR
/* Hardware DMA0 circular RX ring for UART0 (AND9349/D Tables 62-65).
 * libmf's radio_writefifo / radio_readfifo hold EA=0 for ~80-100 us on 136-byte
 * frames, which overruns a 1-byte U0SHREG even with a high-priority CPU ISR at
 * 460800 baud (21.7 us/byte). DMA0 runs in hardware independently of EA, moving
 * each byte straight from U0SHREG into dma_buf[] across a 256-slot circular
 * descriptor ring (5.56 ms of non-stop 460800-baud headroom). */
#define HOST_DMA_RING   256u

struct dma_bd {
    uint16_t bufaddr;           /* XRAM pointer to 1-byte slot */
    uint8_t  buflen_lo;         /* 1 */
    uint8_t  buflen_hi;         /* IRQEN=0, ERREN=0, FMT=00, BUFLEN(11:8)=0 */
    uint8_t  actlen_lo;         /* written by DMA: 1 */
    uint8_t  actlen_hi;         /* written by DMA: bit 7 = DONE, bit 6 = ERROR */
    uint16_t bdaddr;            /* XRAM pointer to next descriptor */
};

static volatile struct dma_bd __xdata dma_bd[HOST_DMA_RING];
static volatile uint8_t __xdata dma_buf[HOST_DMA_RING];
static uint8_t __xdata dma_tail;
volatile uint16_t __xdata host_rx_over;
volatile uint16_t __xdata host_rx_ferr;

static void host_dma_start(void)
{
    uint16_t i;

    DMA0CONFIG = 0x00;
    DMA0ADDR = 0xFFFFu;
    for (i = 0; i < HOST_DMA_RING; i++) {
        dma_bd[i].bufaddr = (uint16_t)&dma_buf[i];
        dma_bd[i].buflen_lo = 1;
        dma_bd[i].buflen_hi = 0;
        dma_bd[i].actlen_lo = 0;
        dma_bd[i].actlen_hi = 0;
        dma_bd[i].bdaddr = (uint16_t)&dma_bd[(uint8_t)(i + 1u)];
    }
    dma_tail = 0;
    host_rx_over = 0;
    host_rx_ferr = 0;
    DMA0ADDR = (uint16_t)dma_bd;
    DMA0CONFIG = 0x92;          /* D0RUN (0x80) | D0SOURCE = 10010 (UART 0 Receive) */
}
#else
#ifdef SHELFHW_HOST_RX_RING
#define HOST_RX_RING    SHELFHW_HOST_RX_RING
#else
#define HOST_RX_RING    2048u
#endif
static uint8_t __xdata host_rx_buf[HOST_RX_RING];
static volatile uint16_t __xdata host_rx_head;
static volatile uint16_t __xdata host_rx_tail;

static void host_rx_pump(void)
{
    while (U0STATUS & 0x01) {
        uint8_t c = U0SHREG;
        uint16_t next;

        U0CTRL |= 0x04;             /* re-arm the RX flag, like iocore */
        next = (uint16_t)((host_rx_head + 1u) & (HOST_RX_RING - 1u));
        if (next != host_rx_tail) { /* full: drop, the frame will be retried */
            host_rx_buf[host_rx_head] = c;
            host_rx_head = next;
        }
    }
}
#endif

void log_putc(uint8_t c)
{
#if !SHELF_LOG_UART
    (void)c;
    return;
#else
    if (log_quiet)
        return;
    while (!(U0STATUS & 0x04))      /* wait for U0TXEMPTY */
#if !SHELF_HOST_RX_ISR
        host_rx_pump();             /* free time: swallow anything arriving */
#else
        ;
#endif
    U0SHREG = c;
#if !SHELF_FIX_UART_SLEEP
    /* U0TXIE. No UART interrupt is enabled to clear it again, and libmf's wtimer_cansleep()
     * asks uart_txidle(), which reports "busy" for as long as the bit is set: after the
     * first logged character the MCU only ever reaches Standby, never Sleep. Only built
     * with SHELF_FIX_UART_SLEEP=0, the Standby baseline. */
    U0CTRL |= 0x08;
#endif
#endif
}

void log_puts(const char *s)
{
#if !SHELF_LOG_UART
    (void)s;
    return;
#endif
    while (*s)
        log_putc((uint8_t)*s++);
}

static void log_nibble(uint8_t n)
{
    log_putc((uint8_t)(n < 10 ? '0' + n : 'a' + n - 10));
}

void log_hex8(uint8_t v)
{
    log_nibble((uint8_t)(v >> 4));
    log_nibble((uint8_t)(v & 0x0F));
}

void log_hex16(uint16_t v)
{
    log_hex8((uint8_t)(v >> 8));
    log_hex8((uint8_t)v);
}

/* 32-bit decimal without a buffer: the tag has no internal RAM to spare for one,
 * so print the high part with log_dec() and the low four digits by hand. */
void log_dec32(uint32_t v)
{
    uint16_t r;

    if (v > 0xFFFFu) {
        log_dec((uint16_t)(v / 10000u));
        r = (uint16_t)(v % 10000u);
        log_putc((uint8_t)('0' + r / 1000u));
        r = (uint16_t)(r % 1000u);
        log_putc((uint8_t)('0' + r / 100u));
        r = (uint16_t)(r % 100u);
        log_putc((uint8_t)('0' + r / 10u));
        r = (uint16_t)(r % 10u);
        log_putc((uint8_t)('0' + r));
    } else {
        log_dec((uint16_t)(v & 0xFFFFu));
    }
}

void log_dec(uint16_t v)
{
    char buf[5];
    uint8_t n = 0;

    do {
        buf[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n)
        log_putc((uint8_t)buf[--n]);
}

void log_sdec(int16_t v)
{
    if (v < 0) {
        log_putc('-');
        log_dec((uint16_t)(-v));
    } else {
        log_dec((uint16_t)v);
    }
}

void log_nl(void)
{
    log_putc('\r');
    log_putc('\n');
}

/* ── bring-up ─────────────────────────────────────────────────────────── */

/* ── software ammeter ─────────────────────────────────────────────────────
 * Only the idle call itself is timed, and its span is booked to Sleep or Standby according
 * to what wtimer_idle() actually did (while the receiver is on the MCU only reaches
 * Standby). Everything else - the boot, the callbacks, a transfer, a blocking LED pulse -
 * is the CPU running, and is whatever remains of the uptime. The stamp used to be taken
 * *before* the callbacks ran, which booked every poll's working time as sleep.
 *
 * One idle is at most 0xF000 ticks (libmf's WTIMER0_MARGIN), so 16-bit spans are enough.
 * Sleep is carried into seconds: a 32-bit tick count wraps after 97 days, and the cell
 * has to last years. */
static uint32_t __xdata meter_standby;      /* ticks in Standby                             */
static uint32_t __xdata meter_asleep_s;     /* whole seconds in Sleep ...                   */
static uint16_t __xdata meter_asleep_frac;  /* ... and the ticks that do not fill one yet   */
static uint32_t __xdata meter_radio_since;
static uint32_t __xdata meter_radio;

#if SHELF_LOG_UART
/* The UART and its baud timer. Called at boot and again after every wake from Sleep: Sleep
 * powers the peripherals down and their registers come back at reset values, and log_putc()
 * waits for U0TXEMPTY, so a UART left unconfigured would hang the tag on its next log line. */
static void log_uart_start(void)
{
    uart_timer0_baud(CLKSRC_FRCOSC, 115200, 20000000);
#if SHELF_HOST_RX_ISR
    /* Same register setup as libmf's uart0_init(0, 8, 1) without pulling in its
     * uart0_irq / FIFO tables: Timer 0 BRG, 8N1, RX deglitch on, RX+TX enabled,
     * U0TXIE off. host_rx_init() enables EIE_4 once the hub's boot is done. */
    U0MODE = 0x41;
    U0CTRL = 0x07;
    EIE_4 = 0;
#else
    uart0_init(0, 8, 1);
    /* libmf's uart0_init() ends with EIE_4 = 1: it enables the UART0 interrupt for its own
     * buffered driver, with the receive interrupt armed (U0CTRL = 0x07). This firmware polls
     * the UART and has NO handler at that vector (0x5B is in the middle of other code), so
     * the first received byte would jump into garbage. At boot shelfhw_init() happened to
     * clear EIE afterwards; the wake from Sleep did not, and PB5 - the UART's RX pin - is
     * also the panel's reset line: the reset pulse of an image BEGIN is a start bit. That
     * crashed the tag on the first image transfer after any Sleep (1.1.0-44/-45: BEGIN
     * acked, then "no ack" for ever). Switch it off right here, for every caller. */
    EIE_4 = 0;
#endif
}
#endif

/* P2 (power audit 2026-12-12): Sleep resets the FRC tuning, and settling it from scratch
 * takes 128 calibration updates (~125 ms in Standby) on EVERY wake - three wakes per 300 s
 * poll, and ~75 back-to-back wakes during a panel refresh. 1 = remember the tuning the last
 * calibration reached and write it back after a wake, so only a short top-up of
 * SHELF_FRC_RESUME_UPDATES updates is needed (the calibration keeps tracking while awake).
 * 0 = the old full 128-update calibration after every wake. */
#ifndef SHELF_FRC_FAST_RESUME
#define SHELF_FRC_FAST_RESUME   1
#endif
#ifndef SHELF_FRC_RESUME_UPDATES
#define SHELF_FRC_RESUME_UPDATES 8
#endif
#if SHELF_FRC_FAST_RESUME
static uint16_t __xdata frc_saved;  /* 0 = no calibration finished yet */
#endif

/* Let the FRC's calibration loop against the 32 kHz crystal settle: `updates` calibration
 * updates, idling in Standby between them (the clock-management interrupt wakes it). */
static void frc_calibrate(uint8_t updates)
{
    uint8_t i = updates;

    OSCCALIB = 0x01;
    IE_5 = 1;
    do {
        while (!(OSCCALIB & 0x40))
            enter_standby();
        (void)FRCOSCFREQ1;
    } while (--i);
    IE_5 = 0;
    OSCCALIB = 0x00;
#if SHELF_FRC_FAST_RESUME
    frc_saved = FRCOSCFREQ;
#endif
}

#if SHELF_MCU_SLEEP
/* What the first wake from Sleep found, logged once so the next build can drop whatever
 * turns out to survive Sleep (see shelfhw_poll()). */
static uint8_t __xdata wake_logged;
static uint8_t __xdata wake_clkcon;
static uint8_t __xdata wake_force;
static uint16_t __xdata wake_frq;

/* After a wake from Sleep. enter_sleep_cont() now really comes back here: the bootloader
 * steps aside on a wake (platform/ax8052/bootloader/src/crtstart.asm), so none of its setup runs and the
 * application has to restore what Sleep reset. AND9349/D only says "CPU registers are not
 * preserved", so restore the whole clock setup of shelfhw_init() rather than guess:
 *  - CLKCON resets to FRC/2 (10 MHz): every baud rate and delay() would be half speed;
 *  - the FRC tuning and its reference setup, and the flash calibration (REF, ADC trims);
 *  - wtimer_preparesleep() switched wake-up timer 1 off (WTCFGB = 0x0F) and dropped its
 *    interrupt from WTIRQEN, and nothing in libmf turns it back on.
 * Not done here on purpose: turn_off_xosc() (the bootloader no longer runs on a wake, so
 * nothing re-forced the XOSC), any PCON write (SWRESET boot loop, see shelfhw_init) and
 * wake-up timer 0, which kept counting through Sleep and woke us. */
static void shelfhw_resume_clocks(void)
{
    flash_apply_calibration();
    CLKCON = 0x00;
    FRCOSCREF = 19531;
    FRCOSCKFILT = 2800;
    LPXOSCGM = 0x90;
    OSCFORCERUN |= 0x08;
    FRCOSCCONFIG = (6 << 3) | CLKSRC_LPXOSC;
    wtimer1_setclksrc(CLKSRC_FRCOSC, 7);
#if SHELF_FRC_FAST_RESUME
    if (frc_saved) {
        FRCOSCFREQ = frc_saved;     /* start from where the last calibration ended */
        frc_calibrate(SHELF_FRC_RESUME_UPDATES);
    } else
#endif
        frc_calibrate(128);
#if SHELF_HOST_RX_ISR
    /* Keep the 20 MHz FRC locked to the 32.768 kHz crystal continuously on the
     * always-powered hub so warming up never drifts the 460800-baud clock. */
    OSCCALIB = 0x01;
#endif
    LPOSCCONFIG = 0x09;
    /* PCON.WAKEUP is set, so this is libmf's wake path: it keeps wake-up timer 0's queue,
     * re-enables both timer interrupts in WTIRQEN and re-reads timer 1's counter */
    wtimer_init();
}
#endif

void shelfhw_init(void)
{
    /* PA3/PA4 carry the 32 kHz LPXOSC crystal */
    ANALOGA |= 0x18;

    /* Park the chip selects of EPD (PA1), NFC (PB1) and flash (PC0) high */
    PORTA |= 0x02;
    PORTB |= 0x02;
    PORTC |= 0x01;
    DIRA |= 0x02;
    DIRB |= 0x02;
    DIRC |= 0x01;

    /* LEDs (PB0, PB6, PB7, PC4): outputs, off */
    DIRB |= 0xC1;
    DIRC |= 0x10;
    led_write(SHELFHW_LED_WHITE, 0);
    led_write(SHELFHW_LED_BLUE, 0);
    led_write(SHELFHW_LED_GREEN, 0);
    led_write(SHELFHW_LED_RED, 0);

    /* Link to the on-chip AX5043 */
    PORTR = 0x0B;
    DIRR = 0x15;
    axradio_setup_pincfg1();

    /* UART0 TX on PB4. RX stays disabled so PB5 (EPD reset) is untouched. With the log
     * off the pin is a plain output held high (nothing is connected to it). */
#if SHELF_LOG_UART
    PALTB |= 0x10;
#else
    PALTB &= (uint8_t)~0x10;
#endif
    DIRB |= 0x10;
    PORTB |= 0x10;

#if SHELF_NFC_POLL
    PALTB &= (uint8_t)~0x08;        /* PB3: plain GPIO ... */
    DIRB &= (uint8_t)~0x08;         /* ... an input ... */
    PORTB |= 0x08;                  /* ... with a pull-up while no field drives it */
    shelfhw_nfc_arm();
#endif
    DPS = 0;
    GPIOENABLE = 1;

    flash_apply_calibration();
    CLKCON = 0x00;

    /* 20 MHz FRC oscillator slaved to the 32 kHz LPXOSC crystal - the AXSEM
     * bootloader's sequence, needed for an exact 38400 baud. */
    FRCOSCREF = 19531;
    FRCOSCKFILT = 2800;
    LPXOSCGM = 0x90;
    /* Keep both XRAM halves across Sleep, or the tag loses its whole state on the
     * first sleep. Only the low nibble is kept: PCON.SWRESET reads back 1 after a
     * software reset, and writing that bit back re-arms the reset (that mistake
     * boot-looped the tag; never write PCON from the poll path). */
    PCON = (uint8_t)((PCON & 0x0C) | 0x0C);
    OSCFORCERUN |= 0x08;            /* force the 32 kHz LPX crystal (wake timer) */
    /* Bit 2 (XOSC FRUN) is NOT the radio's 26 MHz crystal: it is the MCU's own fast crystal
     * oscillator on PA0/PA1, which on this board are the panel's D/C and chip select.
     * AND9349/D table 50: never enable it without a crystal there, and once enabled it runs
     * until it sees falling edges on its pins or a reset. This code used to force it on, and
     * the bootloader still does on every reset, so switch it off explicitly: libmf clears
     * the force bit and toggles PA0/PA1 a few times (no SPI clock, so the panel ignores it),
     * then restores both pins. */
#if SHELF_FIX_XOSC
    turn_off_xosc();
#else
    OSCFORCERUN |= 0x04;            /* the old behaviour, for comparison builds only */
#endif
    FRCOSCCONFIG = (6 << 3) | CLKSRC_LPXOSC;
    WTCFGB = (1 << 3) | CLKSRC_LPXOSC;
    frc_calibrate(128);
#if SHELF_HOST_RX_ISR
    /* Keep the 20 MHz FRC locked to the 32.768 kHz crystal continuously on the
     * always-powered hub so warming up never drifts the 460800-baud clock. */
    OSCCALIB = 0x01;
#endif

    /* Wake-up timers as the radio engine expects them */
    LPOSCCONFIG = 0x09;
#if SHELF_WAKE_LPXOSC
    /* 32.768 kHz / 64 = 512 Hz. Prescaler 6 measured ~1024 Hz on hardware
     * (60 counted seconds in 30 real ones), i.e. one divider step lower, which
     * halved every interval and timeout; 7 is the step that matches
     * SHELFHW_TICKS_PER_S. */
    wtimer0_setclksrc(CLKSRC_LPXOSC, 7);
#else
    wtimer0_setclksrc(CLKSRC_LPOSC, 0x01); /* internal RC at 640 Hz */
#endif
    wtimer1_setclksrc(CLKSRC_FRCOSC, 7);
    wtimer_init();

    /* 115200: the timer reload rounds to 11 from 20 MHz (113.6 kbaud, 1.4% low,
     * the same rounding 38400 already had). Both boards and their bootloaders
     * have to agree, so the baud lives next to the UART setup on both sides. */
#if SHELF_LOG_UART
    log_uart_start();
    log_quiet = (uint8_t)(SHELF_LOG_MUTE == 1 || SHELF_LOG_MUTE == 3);
#endif

    IE = 0x40;
    EIE = 0x00;
    E2IE = 0x00;
    EA = 1;

    rnd_state = (uint16_t)wtimer0_curtime();
    /* The radio is on from sl_init() until the first sleep, so the meter has to
     * start counting from boot. Left at 0, the first shelfhw_radio_sleep()
     * credited the entire uptime to the radio (radio > uptime in the pow line). */
    meter_radio_since = wtimer0_curtime();
}

void shelfhw_poll_awake(void)
{
    wtimer_runcallbacks();
}

void host_rx_init(void)
{
    DIRB &= (uint8_t)~0x20;         /* PB5 input ... */
    PORTB |= 0x20;                  /* ... with pull-up, UART0 RX is enabled by U0CTRL */
#if SHELF_HOST_RX_ISR
    EIE_4 = 0;                      /* DMA0 services U0SHREG; no CPU UART0 IRQ */
    while (U0STATUS & 0x01) {       /* drop any byte latched before RX was enabled */
        (void)U0SHREG;
        U0CTRL |= 0x04;
    }
    U0CTRL = 0x07;                  /* U0RXEN | U0TXEN | U0RXIE (U0TXIE stays 0) */
    host_dma_start();
#else
    host_rx_head = 0;
    host_rx_tail = 0;
#endif
}

#if SHELF_HOST_RX_ISR
void host_uart_baud(uint32_t baud)
{
    /* Wait until the final byte and its stop bit have left the shift register before
     * retiming Timer 0, so the host receives "OK baud ..." cleanly at the old speed. */
    while (!(U0STATUS & 0x04))      /* U0TXEMPTY */
        ;
    while (!(U0STATUS & 0x40))      /* U0TXIDLE */
        ;
    delay(150);                     /* margin past the last stop bit at 115200 */
    DMA0CONFIG = 0x00;
    DMA0ADDR = 0xFFFFu;
    uart_timer0_baud(CLKSRC_FRCOSC, baud, 20000000);
    while (U0STATUS & 0x01) {       /* discard any framing noise from the speed step */
        (void)U0SHREG;
        U0CTRL |= 0x04;
    }
    host_dma_start();
}
#endif

int16_t host_rx_getc(void)
{
    uint8_t c;
#if SHELF_HOST_RX_ISR
    uint8_t st = dma_bd[dma_tail].actlen_hi;

    if (st & 0x80) {                /* DMA DONE */
        c = dma_buf[dma_tail];
        if (st & 0x40)
            host_rx_ferr++;
        dma_bd[dma_tail].actlen_lo = 0;
        dma_bd[dma_tail].actlen_hi = 0;
        dma_tail++;                 /* uint8_t: wraps 255 -> 0 */
        return c;
    }
    if (U0STATUS & 0x02)
        host_rx_over++;
    return -1;
#else
    host_rx_pump();
    if (host_rx_tail != host_rx_head) {
        c = host_rx_buf[host_rx_tail];
        host_rx_tail = (uint16_t)((host_rx_tail + 1u) & (HOST_RX_RING - 1u));
        return c;
    }
    return -1;
#endif
}

/* ── radio power ──────────────────────────────────────────────────────────
 *
 * Between polls nothing has to be heard: the hub only ever answers a POLL, and
 * an image or firmware transfer cannot start until one has arrived. So the
 * transceiver goes to its deep-sleep mode for the gap, which is worth more than
 * everything else on the board together (a listening AX5043 is ~10 mA, the rest
 * of the tag is microamps).
 *
 * If SHELF_XTAL_OFF is set the 26 MHz crystal is released too: it is shared with
 * the transceiver and only forced on for radio work. Waking re-forces it and
 * gives it a few milliseconds to settle before the radio is asked to receive.
 */
static uint16_t __xdata vdd_a, vdd_b, vdd_c, vdd_t;   /* xdata: IRAM is full */

uint16_t shelfhw_measure_vdd(void) __reentrant
{

    /* Never write PCON here. This runs on every poll, and PCON.SWRESET (bit 4)
     * reads back 1 after a software reset, so writing the register back re-arms
     * the reset that just happened: the tag rebooted on the first poll after every
     * OTA and looked exactly like a boot loop, while a hardware reset was fine. */

    ADCCH0CONFIG = 0xD9;        /* all four channels sample VDD */
    ADCCH1CONFIG = 0xD9;
    ADCCH2CONFIG = 0xD9;
    ADCCH3CONFIG = 0xD9;
    ADCCLKSRC = 0x30;           /* start one conversion sweep */
    ADCCONV = 0x01;
    while (ADCCLKSRC & 0x80)    /* wait for it to finish */
        ;
    ADCCLKSRC = 0x07;
    /* Channel 0 is the sweep's first conversion, taken while the ADC is still waking: it
     * read low on cells with some internal resistance (downward single-poll dips). Drop it
     * and take the median of the other three. */
    vdd_a = ADCCH1VAL;
    vdd_b = ADCCH2VAL;
    vdd_c = ADCCH3VAL;
    if (vdd_a > vdd_b) {
        vdd_t = vdd_a;
        vdd_a = vdd_b;
        vdd_b = vdd_t;
    }
    /* a <= b now; the median is b, unless c is below it */
    if (vdd_b > vdd_c)
        vdd_b = (vdd_a > vdd_c) ? vdd_a : vdd_c;
    /* VDDIO = value * 10 / 65536 - 4.5 V, in V * 256 = (value >> 3) * 5 / 16 - 1152,
     * rounded. The old "+ (v >> 2)" step truncated twice: it read ~4 mV low and never
     * produced every fifth code. */
    vdd_b >>= 3;
    return (uint16_t)((uint16_t)(vdd_b * 5u + 8u) >> 4) - (9u << 7);
}

static uint8_t __xdata radio_deep;  /* radio parked in AX5043 deep sleep: SPI pins are GPIO */


/* the uptime minus the two idle states; correct modulo 2^32 across the timer's wrap */
uint32_t shelfhw_awake_ticks(void)
{
    return wtimer0_curtime() - meter_standby
           - meter_asleep_s * SHELFHW_TICKS_PER_S - meter_asleep_frac;
}
uint32_t shelfhw_standby_ticks(void) { return meter_standby; }
uint32_t shelfhw_asleep_s(void)      { return meter_asleep_s; }
uint32_t shelfhw_radio_on_ticks(void)
{
    /* the radio is on right now: count the time since it woke */
    if (!radio_deep)
        return meter_radio + (wtimer0_curtime() - meter_radio_since);
    return meter_radio;
}

/* The log lines around the radio's sleep and wake used to hold the CPU for 1-3 ms each (87 us
 * per character at 115200). A tag with the log muted locked up while the same build with the
 * log on ran fine, so that gap was doing real work: the radio engine needs a moment after a
 * mode change before the next SPI access. Make it explicit instead of a side effect. */
static void radio_settle(uint8_t n100us)
{
    while (n100us--)
        delay(100);
}

void shelfhw_radio_sleep(void)
{
    /* close the radio-on interval */
    if (!radio_deep) {
        meter_radio += wtimer0_curtime() - meter_radio_since;
        meter_radio_since = wtimer0_curtime();
    }
#if SHELF_RADIO_DEEPSLEEP
    /* The AX5043's own deep sleep: the 26 MHz XTAL stops, which is the ~1 mA
     * saving. The MCU runs from the internal FRC (CLKCON = 0 = FRCOSC), so it
     * keeps executing; the engine wakes the transceiver with the 0xAB wake
     * protocol from axradio_set_mode(ASYNC_RECEIVE) -- see shelfhw_radio_wake(). */
    {
        uint8_t err = axradio_set_mode(AXRADIO_MODE_DEEPSLEEP);

        radio_deep = (uint8_t)(err == AXRADIO_ERR_NOERROR);
        radio_settle(16);           /* ~1.6 ms: what the "rslp" log line took */
        /* The engine's own view, logged whether or not it worked: err != 0 means
         * the transceiver never went down, and then every "off" period is at
         * receiver current. mode==2 (AXRADIO_MODE_DEEPSLEEP) is the engine
         * agreeing that it did. */
        log_puts("rslp err=");
        log_dec(err);
        log_puts(" eng=");
        log_dec(axradio_get_mode());
        log_nl();
    }
#else
    /* AXRADIO_MODE_OFF = ax5043_off(): receiver, synth and baseband down, XTAL
     * kept running (PWRSTATE_XTAL_ON + POWERDOWN). Reliable, but pays ~1 mA. */
    (void)axradio_set_mode(AXRADIO_MODE_OFF);
#endif
    disable_radio_interrupt_in_mcu_pin();
#if SHELF_XTAL_OFF
    OSCFORCERUN &= (uint8_t)~0x04;  /* stop forcing the 26 MHz crystal */
#endif
}

uint8_t shelfhw_radio_wake(void)
{
    uint8_t err;
    uint8_t tries = 8;

    /* Start the radio-on interval here. Without this stamp the meter measured
     * from the previous *sleep*, so every poll was charged a whole minute of
     * receiver time instead of the ~1.5 s window. */
    meter_radio_since = wtimer0_curtime();

    /* Wake first, then let the PLL lock: waiting *before* the mode change left
     * the transmitter off-frequency on the first frame after a deep-sleep wake,
     * which is how the hub heard nothing and every poll failed 4/4.
     *
     * The mode change can fail: the deep-sleep wake handshake times out, or the
     * PLL ranging that follows it runs before the crystal has settled. In both
     * cases the engine returns early and stays in AXRADIO_MODE_DEEPSLEEP, so the
     * receiver was never turned on and the tag polled into a dead radio. Settle
     * and retry; the engine re-runs the whole wake sequence from that state. */
    do {
        err = axradio_set_mode(AXRADIO_MODE_ASYNC_RECEIVE);
        if (err == AXRADIO_ERR_NOERROR)
            break;
        {
            uint8_t n = 40;         /* ~4 ms for the crystal to settle */
            while (n--)
                delay(100);
        }
    } while (--tries);
    /* The wake protocol leaves PORTR at 0xEB, which includes pull-ups on PR6/PR7.
     * sl_init() removes them after the first bring-up; do the same here, or those
     * pins stay pulled up for every later transmission. */
    radio_settle(30);               /* ~3 ms: the wake log + register snapshot used to sit here */
    axradio_setup_pincfg2();
    if (err == AXRADIO_ERR_NOERROR) {
        radio_deep = 0;
        enable_radio_interrupt_in_mcu_pin();
    }
#if SHELF_RADIO_DEEPSLEEP
    {
        uint8_t n = 40;             /* ~4 ms for the crystal + PLL to be usable */
        while (n--)
            delay(100);
    }
#endif
    return err;
}

void shelfhw_poll(void)
{
    uint8_t woke;
    uint16_t t0;

    wtimer_runcallbacks();

    /* the idle span starts here, after the callbacks: a poll, the radio wake and a blocking
     * LED pulse all run in there, with the CPU at full current */
    t0 = (uint16_t)wtimer0_curtime();

    EA = 0;
    IE_1 = 1;                       /* wake-up timer (vector 1) ends the idle; no ISR runs, EA is off */
#if SHELF_NFC_POLL
    if (nfc_armed) {
        /* Sleep wakes only on the wake-up timer or a port-change interrupt (AND9349/D, power
         * modes); standby wakes on any enabled interrupt, which EXTIRQ1 already is. So also
         * watch PB3 for a change: the field-detect line is quiet unless a reader is there. */
        (void)PINCHGB;              /* clear the old change flags */
        INTCHGB |= 0x08;
        IE_3 = 1;
    }
#endif
#if SHELF_MCU_SLEEP
    /* Sleep is 85 uA -> ~1.5 uA. CANSLEEPCONT makes libmf save SP + a signature so
     * the startup returns here instead of restarting at 0x0000; CANSLEEP is the
     * plain restarting sleep as a fallback, and CANSTANDBY is the last resort
     * when wtimer_cansleep() says a wake-up is too close. */
    /* Only while the radio is in deep sleep. Sleep wakes on the wake-up timer and the port
     * change only, never on the radio interrupt, and enter_sleep_cont() drops RADIOMUX: with
     * the receiver on, an incoming frame could not wake the MCU and the tag went deaf. Image
     * transfers on 1.1.0-44 got the first DATA frame acked and then "no ack" for every
     * frame after it. Until 1.1.0-44 the U0TXIE veto kept every idle in Standby, which
     * hid this. Standby wakes on any enabled interrupt, the radio's included. */
    woke = wtimer_idle(radio_deep ? (WTFLAG_CANSLEEPCONT | WTFLAG_CANSLEEP | WTFLAG_CANSTANDBY)
                                  : WTFLAG_CANSTANDBY);
#else
    woke = wtimer_idle(WTFLAG_CANSTANDBY);
#endif
#if SHELF_MCU_SLEEP
    if (woke == WTIDLE_SLEEP) {
        /* Sleep powers down the CPU and radio-interface registers (AND9349/D,
         * "Power Modes") and enter_sleep_cont() latched the pins. Nothing in the
         * continue-after-sleep path restores them, so the radio interrupt stayed
         * disabled and the radio SPI mux was gone: the transmit FIFO never got
         * fed and every poll after the first sleep went unheard. */
        wake_clkcon = CLKCON;       /* before anything is restored: see the wake log */
        wake_force = OSCFORCERUN;
        wake_frq = FRCOSCFREQ;
        GPIOENABLE = 1;
        shelfhw_resume_clocks();
        IE = 0x40;
#if SHELF_LOG_UART
        log_uart_start();
#endif

        /* Sleep is only chosen with the radio in deep sleep (above), and
         * shelfhw_radio_wake() -> radio_wakeup_deepsleep() sets DIRR/PORTR/RADIOMUX/RADIOACC
         * up from scratch, so the radio interface needs nothing here. */
        if (!wake_logged) {
            wake_logged = 1;
            log_puts("wake clk=");
            log_hex8(wake_clkcon);
            log_puts(" frun=");
            log_hex8(wake_force);
            log_puts(" frq=");
            log_hex16(wake_frq);
            log_puts(" now frq=");
            log_hex16(FRCOSCFREQ);
            log_nl();
        }
    }
#endif
#if SHELF_NFC_POLL
    if (nfc_armed) {
        if (PINCHGB & 0x08) {       /* PB3 moved while we idled: a reader */
            nfc_event = 2;          /* 2 = port-change wake from sleep/standby */
            nfc_armed = 0;
        }
        INTCHGB &= (uint8_t)~0x08;
        IE_3 = 0;                   /* never let the GPIO interrupt reach a handler */
        if (nfc_armed)
            shelfhw_nfc_arm();      /* sleep reset EXTIRQ and IE: set them up again */
    }
#endif
    IE_1 = 0;
    EA = 1;

    /* book the idle span to what the MCU really did with it */
    t0 = (uint16_t)((uint16_t)wtimer0_curtime() - t0);
    if (woke == WTIDLE_SLEEP) {
        meter_asleep_frac += t0;
        meter_asleep_s += meter_asleep_frac / SHELFHW_TICKS_PER_S;
        meter_asleep_frac %= SHELFHW_TICKS_PER_S;
    } else {
        /* Standby - or work was already waiting and it did not idle at all, which is
         * less than a tick either way */
        meter_standby += t0;
    }
}

/* The build stamp as data, so the version can be read from a .hex file (see shelfver.h). Not
 * static, so the linker keeps it even though only the tap poll reads it. */
#define FWI_SUM (0x53 + 0x4B + 0x46 + 0x57 + SHELF_FW_MAJOR + SHELF_FW_MINOR + SHELF_FW_PATCH \
                 + (SHELF_FW_BUILD & 0xFF) + ((SHELF_FW_BUILD >> 8) & 0xFF))
const __code unsigned char shelf_fw_info[SHELF_FW_INFO_LEN] = {
    'S', 'K', 'F', 'W',
    SHELF_FW_MAJOR, SHELF_FW_MINOR, SHELF_FW_PATCH,
    (SHELF_FW_BUILD & 0xFF), ((SHELF_FW_BUILD >> 8) & 0xFF),
    (0x100 - (FWI_SUM & 0xFF)) & 0xFF
};

/* which board this image is for (shelfboard.h): build-all.py, the server and the tag check it */
SHELF_BOARD_INFO_DEFINE;
