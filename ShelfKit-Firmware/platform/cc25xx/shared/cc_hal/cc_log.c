/**
 * @file cc_log.c
 * @brief log_* helpers on top of cc_uart_putc(), shared by every texas target
 *
 * cc_uart_putc() is the hardware or soft UART on the CC2510 (cc_hal.c) and the USB CDC
 * serial port on the CC2531 (cc253x_hal.c / usb_cdc.c).
 */

#include "cc_hal.h"

/* ── log helpers (same names as platform/ax8052/shared/shelfhw) ─────────────────── */

void log_puts(const char *s)
{
    while (*s)
        cc_uart_putc(*s++);
}

static void put_nib(uint8_t n)
{
    cc_uart_putc((char)(n < 10 ? '0' + n : 'a' + n - 10));
}

void log_hex8(uint8_t v)
{
    put_nib((uint8_t)(v >> 4));
    put_nib((uint8_t)(v & 0x0F));
}

void log_hex16(uint16_t v)
{
    log_hex8((uint8_t)(v >> 8));
    log_hex8((uint8_t)v);
}

void log_dec(uint16_t v)
{
    char buf[6];
    uint8_t i = 0;

    do {
        buf[i++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (i)
        cc_uart_putc(buf[--i]);
}

void log_sdec(int16_t v)
{
    if (v < 0) {
        cc_uart_putc('-');
        v = -v;
    }
    log_dec((uint16_t)v);
}

void log_nl(void)
{
    cc_uart_putc('\r');
    cc_uart_putc('\n');
}

