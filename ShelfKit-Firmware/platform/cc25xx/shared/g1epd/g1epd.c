/**
 * @file g1epd.c
 * @brief G1 4.4" display co-processor link, see g1epd.h
 *
 * Bit-banged: the pins are only known at run time, and the link is slow anyway (the
 * co-processor wants ~10 us between bytes and a handshake per 50-byte line).
 */

#include "cc_hal.h"
#include "cc_gpio.h"
#include "g1epd.h"

#define LINES_TOTAL     (2u * G1_H)

static struct g1_pins __xdata pin;
static uint16_t __xdata line_no;        /* lines completed in this frame */
static uint8_t __xdata col;             /* bytes into the current line */
static uint8_t __xdata open;

void g1_setup(const struct g1_pins __xdata *p)
{
    pin.en = p->en;              /* SDCC 3.6 cannot assign structs */
    pin.en_on = p->en_on;
    pin.en2 = p->en2;
    pin.cs = p->cs;
    pin.clk = p->clk;
    pin.mosi = p->mosi;
    pin.busy = p->busy;
    cc_gpio_out(pin.cs, 0);
    cc_gpio_out(pin.clk, 0);
    cc_gpio_out(pin.mosi, 0);
    cc_gpio_input(pin.busy, CC_PULL_DOWN);
    /* both EN pins at the same level, always: they may be one net */
    cc_gpio_out(pin.en, (uint8_t)!pin.en_on);
    cc_gpio_out(pin.en2, (uint8_t)!pin.en_on);
    open = 0;
}

void g1_power(uint8_t on)
{
    uint8_t lvl = on ? pin.en_on : (uint8_t)!pin.en_on;

    if (pin.en != CC_PIN_NONE)
        cc_gpio_set(pin.en, lvl);
    if (pin.en2 != CC_PIN_NONE)
        cc_gpio_set(pin.en2, lvl);
}

void g1_spi_byte(uint8_t b)
{
    uint8_t i;

    for (i = 0; i < 8; i++) {
        cc_gpio_set(pin.mosi, (uint8_t)(b & 0x80));
        cc_gpio_set(pin.clk, 1);
        b <<= 1;
        cc_gpio_set(pin.clk, 0);
    }
    cc_delay_us(10);
}

static uint8_t wait_busy_low(uint16_t timeout_ms)
{
    uint16_t t0 = cc_ms();

    while (cc_gpio_read(pin.busy)) {
        if ((uint16_t)(cc_ms() - t0) > timeout_ms)
            return G1_ERR_TIMEOUT;
    }
    return G1_OK;
}

uint8_t g1_begin(uint8_t temperature, uint16_t wake_ms)
{
    open = 0;
    g1_power(1);
    cc_delay_ms(wake_ms);
    cc_gpio_set(pin.cs, 1);
    cc_delay_ms(wake_ms);
    cc_gpio_set(pin.cs, 0);
    cc_delay_ms(1);
    g1_spi_byte(0x88);
    g1_spi_byte(temperature);
    cc_delay_ms(1);
    if (!cc_gpio_read(pin.busy))
        return G1_ERR_BUSY_LOW;
    if (wait_busy_low(1000))
        return G1_ERR_TIMEOUT;
    line_no = 0;
    col = 0;
    open = 1;
    return G1_OK;
}

uint8_t g1_write_byte(uint8_t b)
{
    if (!open || line_no >= LINES_TOTAL)
        return G1_ERR_STATE;
    g1_spi_byte(b);
    if (++col < G1_LINE_BYTES)
        return G1_OK;
    col = 0;
    line_no++;
    cc_delay_ms(1);
    if (line_no == LINES_TOTAL)         /* the last line is not acknowledged */
        return G1_OK;
    return wait_busy_low(1000);
}

uint8_t g1_write(const uint8_t __xdata *data, uint16_t n)
{
    uint8_t r;

    while (n--) {
        r = g1_write_byte(*data++);
        if (r)
            return r;
    }
    return G1_OK;
}

uint8_t g1_end(uint16_t timeout_ms, uint16_t __xdata *refresh_ms)
{
    uint16_t t0;
    uint8_t r = G1_OK;

    if (!open || line_no != LINES_TOTAL)
        r = G1_ERR_STATE;
    open = 0;
    cc_delay_ms(50);
    cc_gpio_set(pin.cs, 1);
    t0 = cc_ms();
    if (r == G1_OK)
        r = wait_busy_low(timeout_ms);
    if (refresh_ms)
        *refresh_ms = (uint16_t)(cc_ms() - t0);
    g1_power(0);
    cc_gpio_set(pin.cs, 0);
    return r;
}
