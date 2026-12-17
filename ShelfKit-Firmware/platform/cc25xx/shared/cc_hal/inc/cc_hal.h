/**
 * @file cc_hal.h
 * @brief CC2510 board layer shared by probes/mariner, jupiter/io and jupiter/io-probe
 *
 * - clock: the 26 MHz crystal, CPU and timer ticks at full speed
 * - a 1 kHz millisecond counter on Timer 1 (modulo mode, interrupt)
 * - a host UART: USART0 on alt. location 1 (P0_3 TX, P0_2 RX) or USART1 on alt. location 2
 *   (P1_6 TX, P1_7 RX), chosen with CC_UART (0 or 1), 115200 8N1; RX into a 256-byte ring
 *   from the RX interrupt, TX polled
 * - the log_* helpers the shelflink code and the hub print with (same names as on the Axsem
 *   targets, so code moves between them unchanged)
 * - a pseudo random number from the CC2510's random generator
 *
 * The interrupt handlers are declared here on purpose: SDCC only places an ISR in the vector
 * table when its prototype is visible in the file that holds main(), so every main.c includes
 * this header.
 */

#ifndef CC_HAL_H
#define CC_HAL_H

#include <stdint.h>
#ifdef CC253X
#include <cc2530.h>             /* CC2530 / CC2531: 32 MHz, USB on the CC2531 */
#else
#include <cc2510fx.h>
#endif

#ifndef CC_UART
#define CC_UART         0       /* 0: USART0 alt.1 P0_3/P0_2, 1: USART1 alt.2 P1_6/P1_7 */
#endif
#ifndef CC_UART_BAUD_M
#define CC_UART_BAUD_M  34      /* 115200 baud from 26 MHz (SWRS055 "Commonly used baud rates") */
#endif
#ifndef CC_UART_BAUD_E
#define CC_UART_BAUD_E  12
#endif

void cc_clock_init(void);

/* Milliseconds since cc_timer_init(), wrapping at 65536. Compare with differences only. */
void cc_timer_init(void);
uint16_t cc_ms(void);
void cc_delay_ms(uint16_t ms);
void cc_delay_us(uint16_t us);          /* busy loop, roughly calibrated, interrupts stay on */

void cc_uart_init(void);
int16_t host_rx_getc(void);             /* next received byte, -1 when the ring is empty */
uint8_t host_rx_overruns(void);         /* bytes dropped because the ring was full */
void cc_uart_putc(char c);

void log_puts(const char *s);
void log_hex8(uint8_t v);
void log_hex16(uint16_t v);
void log_dec(uint16_t v);
void log_sdec(int16_t v);
void log_nl(void);

uint16_t cc_random(void);

/* CC_LOG_SOFT_PIN = (port << 4) | bit: log on a bit-banged TX pin instead of the USART
 * (a tag with no free USART pins, e.g. the debug header's DC pad, P2_2 = 0x22). 115200 8N1,
 * timed with Timer 3; nothing is received. */

/* On the CC2531 (CC253X defined) the "UART" is the USB CDC serial port (usb_cdc.c):
 * cc_uart_init() brings USB up, host_rx_getc() and cc_uart_putc() also service it.
 *
 * At the same time USART0 runs on P0_2 (RX) / P0_3 (TX), 115200 8N1: the first two pins of the
 * stick's IO connector. Both links take commands, one whole line at a time, and both get every
 * line printed. Nothing has to be chosen; a link with nobody on it costs nothing. */
#ifdef CC253X
#define HOST_DROP_LINE  0x18            /* from host_rx_getc(): forget the line so far, its sender
                                         * went quiet halfway and the other link has something */
uint8_t cc_host_on_pins(void);          /* 1: the last byte read came from the pins */
void cc_pins_puts(const char *s);       /* print on the pins only */
void cc_pins_baud(uint8_t fast);        /* 1: 460800, 0: 115200; waits for what is being sent */
void cc_urx0_isr(void) __interrupt(URX0_VECTOR);
void cc_utx0_isr(void) __interrupt(UTX0_VECTOR);
#endif

/* ISRs: keep these prototypes visible to main.c (see above) */
void cc_t1_isr(void) __interrupt(T1_VECTOR);
#if defined(CC253X) || defined(CC_LOG_SOFT_PIN)
/* its own, above, or no UART receive interrupt */
#elif CC_UART == 0
void cc_urx_isr(void) __interrupt(URX0_VECTOR);
#else
void cc_urx_isr(void) __interrupt(URX1_VECTOR);
#endif

#endif /* CC_HAL_H */
