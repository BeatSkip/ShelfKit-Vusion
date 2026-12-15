/**
 * @file i2c_sw.c
 * @brief Open-drain bit-banged I2C master (~250 kHz at 24 MHz Fsys)
 *
 * Uses CH552 open-drain + weak internal pull-up mode (P1_MOD_OC=1, P1_DIR_PU=1)
 * alongside the INA219 breakout's external pull-ups. Writing 1 releases the line
 * high; writing 0 drives it low cleanly without push-pull bus contention.
 */

#include "board_config.h"
#include "i2c_sw.h"

static void i2c_half_delay(void)
{
    /* ~1.5-2 us at 24 MHz E8051 -> ~200-300 kHz I2C (well inside INA219's 400 kHz spec) */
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
        nop
        nop
        nop
        nop
    __endasm;
}

static void scl_high_wait(void)
{
    uint16_t guard = 2000u;
    I2C_SCL_PIN = 1;
    /* Respect clock stretching with a bounded timeout */
    while (!I2C_SCL_PIN && --guard) {
        /* wait */
    }
    i2c_half_delay();
}

void i2c_init(void)
{
    uint8_t i;

    /* Release both lines first, then configure open-drain with internal pull-up */
    I2C_SDA_PIN = 1;
    I2C_SCL_PIN = 1;
    P1_MOD_OC |= (I2C_SDA_BIT | I2C_SCL_BIT);
    P1_DIR_PU |= (I2C_SDA_BIT | I2C_SCL_BIT);

    /* Bus recovery: 9 clocks with SDA high in case a slave was interrupted mid-read */
    for (i = 0; i < 9u; i++) {
        I2C_SCL_PIN = 0;
        i2c_half_delay();
        I2C_SCL_PIN = 1;
        i2c_half_delay();
    }
    i2c_stop();
}

void i2c_start(void)
{
    I2C_SDA_PIN = 1;
    scl_high_wait();
    I2C_SDA_PIN = 0;
    i2c_half_delay();
    I2C_SCL_PIN = 0;
    i2c_half_delay();
}

void i2c_stop(void)
{
    I2C_SDA_PIN = 0;
    i2c_half_delay();
    scl_high_wait();
    I2C_SDA_PIN = 1;
    i2c_half_delay();
}

uint8_t i2c_write_byte(uint8_t b)
{
    uint8_t i;
    uint8_t ack;

    for (i = 0; i < 8u; i++) {
        I2C_SDA_PIN = (b & 0x80u) ? 1 : 0;
        b <<= 1;
        i2c_half_delay();
        scl_high_wait();
        I2C_SCL_PIN = 0;
        i2c_half_delay();
    }

    /* Release SDA and sample slave ACK */
    I2C_SDA_PIN = 1;
    i2c_half_delay();
    scl_high_wait();
    ack = I2C_SDA_PIN ? 0u : 1u;
    I2C_SCL_PIN = 0;
    i2c_half_delay();
    return ack;
}

uint8_t i2c_read_byte(uint8_t ack)
{
    uint8_t i;
    uint8_t b = 0;

    I2C_SDA_PIN = 1;
    for (i = 0; i < 8u; i++) {
        b <<= 1;
        i2c_half_delay();
        scl_high_wait();
        if (I2C_SDA_PIN) {
            b |= 1u;
        }
        I2C_SCL_PIN = 0;
        i2c_half_delay();
    }

    /* Drive ACK (0) or NACK (1) */
    I2C_SDA_PIN = ack ? 0 : 1;
    i2c_half_delay();
    scl_high_wait();
    I2C_SCL_PIN = 0;
    I2C_SDA_PIN = 1;
    i2c_half_delay();
    return b;
}

uint8_t i2c_probe(uint8_t addr7)
{
    uint8_t ok;
    i2c_start();
    ok = i2c_write_byte((uint8_t)(addr7 << 1));
    i2c_stop();
    return ok;
}
