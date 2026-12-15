/**
 * @file cc_gpio.c
 * @brief Run-time pin access, see cc_gpio.h
 *
 * PxSEL is cleared for a pin that is used here (general purpose I/O, not a peripheral).
 * PxINP bit = 1 means tri-state (no pull); P2INP bits 5..7 (PDUP0..2) pick pull-down (1)
 * or pull-up (0) for ports 0..2, and P2INP bits 0..4 are the P2 pins' tri-state bits.
 */

#include <cc2510fx.h>
#include "cc_gpio.h"
#include "cc_hal.h"

/* P2SEL is not one bit per pin: bit 0 = P2_0, bit 1 = P2_3, bit 2 = P2_4, bits 3..6 are
 * Port 1 peripheral priorities; P2_1 / P2_2 (debug) have no select bit. */
static uint8_t p2sel_mask(uint8_t bit)
{
    return bit == 0 ? 0x01 : bit == 3 ? 0x02 : bit == 4 ? 0x04 : 0x00;
}

void cc_gpio_set(uint8_t pin, uint8_t level)
{
    uint8_t m = (uint8_t)(1u << (pin & 7));

    switch (pin >> 4) {
    case 0: if (level) P0 |= m; else P0 &= (uint8_t)~m; break;
    case 1: if (level) P1 |= m; else P1 &= (uint8_t)~m; break;
    case 2: if (level) P2 |= m; else P2 &= (uint8_t)~m; break;
    }
}

void cc_gpio_out(uint8_t pin, uint8_t level)
{
    uint8_t m = (uint8_t)(1u << (pin & 7));

    if (pin == CC_PIN_NONE)
        return;
    cc_gpio_set(pin, level);            /* level first, so the pin never glitches */
    switch (pin >> 4) {
    case 0: P0SEL &= (uint8_t)~m; P0DIR |= m; break;
    case 1: P1SEL &= (uint8_t)~m; P1DIR |= m; break;
    case 2: P2SEL &= (uint8_t)~p2sel_mask(pin & 7); P2DIR |= m; break;
    }
}

void cc_gpio_port_pull(uint8_t port, uint8_t up)
{
    uint8_t m = (uint8_t)(0x20u << port);          /* PDUP0 = bit 5, PDUP1 = 6, PDUP2 = 7 */

    if (up)
        P2INP &= (uint8_t)~m;
    else
        P2INP |= m;
}

void cc_gpio_input(uint8_t pin, uint8_t pull)
{
    uint8_t m = (uint8_t)(1u << (pin & 7));
    uint8_t port = (uint8_t)(pin >> 4);

    if (pin == CC_PIN_NONE)
        return;
    switch (port) {
    case 0:
        P0SEL &= (uint8_t)~m;
        P0DIR &= (uint8_t)~m;
        if (pull == CC_PULL_NONE) P0INP |= m; else P0INP &= (uint8_t)~m;
        break;
    case 1:
        P1SEL &= (uint8_t)~m;
        P1DIR &= (uint8_t)~m;
        if (pull == CC_PULL_NONE) P1INP |= m; else P1INP &= (uint8_t)~m;
        break;
    case 2:
        P2SEL &= (uint8_t)~p2sel_mask(pin & 7);
        P2DIR &= (uint8_t)~m;
        if (pull == CC_PULL_NONE) P2INP |= m; else P2INP &= (uint8_t)~m;
        break;
    }
    if (pull != CC_PULL_NONE)
        cc_gpio_port_pull(port, pull == CC_PULL_UP);
}

uint8_t cc_gpio_read(uint8_t pin)
{
    uint8_t m = (uint8_t)(1u << (pin & 7));

    switch (pin >> 4) {
    case 0: return (P0 & m) ? 1 : 0;
    case 1: return (P1 & m) ? 1 : 0;
    case 2: return (P2 & m) ? 1 : 0;
    }
    return 0;
}

void cc_gpio_log_name(uint8_t pin)
{
    char s[5];

    if (pin == CC_PIN_NONE) {
        log_puts("none");
        return;
    }
    s[0] = 'P';
    s[1] = (char)('0' + (pin >> 4));
    s[2] = '_';
    s[3] = (char)('0' + (pin & 7));
    s[4] = 0;
    log_puts(s);
}
