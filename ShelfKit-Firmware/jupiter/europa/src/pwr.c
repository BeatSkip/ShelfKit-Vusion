/**
 * @file pwr.c
 * @brief Control of the transistor-driven lines PA2 (U5) and PA5 (U4)
 *
 * Pins are only touched when their PWR_USE_x define is 1; untouched pins
 * keep whatever function they had before. On/off levels per pin come from
 * the PWR_x_ACTIVE_HIGH defines in pwr.h.
 */

#include "shelf_config.h"   /* SHELF_NFC_RAIL_HOLD / SHELF_NFC_POLL pick the rail policy */
#include "pwr.h"
#include "rail.h"         /* the run-time rail policy (SM_OP_SET_RAIL) */

/* Bit mask of the selected pins in PORTA/DIRA */
static uint8_t pwr_mask(void)
{
    uint8_t m = 0;
#if PWR_USE_U4
    m |= 0x20;                  /* PA5 */
#endif
#if PWR_USE_U5
    m |= 0x04;                  /* PA2 */
#endif
    return m;
}

/* PORTA bits that mean "on" for each selected pin */
static uint8_t pwr_on_level(void)
{
    uint8_t l = 0;
#if PWR_USE_U4
    if (PWR_U4_ACTIVE_HIGH)
        l |= 0x20;
#endif
#if PWR_USE_U5
    if (PWR_U5_ACTIVE_HIGH)
        l |= 0x04;
#endif
    return l;
}

void pwr_park_u5(void)
{
    /* PA2 has no pull resistor: released, it holds a stray level and can leave U5 on.
     * The vendor start-up leaves it an analog input, which is why a normal boot is
     * fine, but nothing guarantees that after a wake. Output low = U5 off. */
    ANALOGA &= (uint8_t)~0x04;
    PORTA &= (uint8_t)~0x04;
    DIRA |= 0x04;
}

void pwr_init(void)
{
    pwr_park_u5();
    DIRA |= pwr_mask();         /* selected pins become outputs */
    pwr_off();
}

/* P1c (power audit 2026-12-12), for builds that really cut the rail between uses: every
 * signal into the panel, flash and NFC chip is driven LOW (or left an input without its
 * pull-up) before the rail goes off. Left high, the chip selects, D/C and reset back-power
 * the unpowered chips through their input clamps - C7EC on 1.1.0-50 drew milliamps that
 * way after an image. The SPI master is switched off so SCK/MOSI are plain port pins;
 * spi_init() and the panel's own init set everything up again after pwr_on(). */
static void pwr_park_rail_pins(void)
{
    SPMODE = 0x00;
    PORTA &= (uint8_t)~0x03;        /* PA0 panel D/C, PA1 panel CS */
    DIRA |= 0x03;
    PORTB &= (uint8_t)~0x26;        /* PB5 panel reset low; PB1 NFC CS & PB2 BUSY pull-ups off */
    DIRB |= 0x20;
    DIRB &= (uint8_t)~0x06;         /* PB1 NFC CS (ext ~84 kOhm pull-up, -39.5 uA) & PB2 BUSY inputs */
    if (!NFC_ON()) {
        PORTB &= (uint8_t)~0x08;    /* PB3 NFC field detect: nothing listens, drive it low */
        DIRB |= 0x08;
    }
    PORTC &= (uint8_t)~0x0F;        /* PC0 flash CS, PC1 SCK, PC2 MOSI low; PC3 MISO pull-up off */
    DIRC |= 0x07;
    DIRC &= (uint8_t)~0x08;
}

uint8_t pwr_is_on(void)
{
    uint8_t m = pwr_mask();
    return (uint8_t)(((DIRA & m) == m) && ((PORTA & m) == pwr_on_level()));
}

void pwr_on(void)
{
    uint8_t m = pwr_mask();
#if !PWR_USE_U5
    pwr_park_u5();
#endif
    PORTA = (uint8_t)((PORTA & (uint8_t)~m) | pwr_on_level());
    DIRA |= m;
    if (!RAIL_HOLD()) {
        /* the chip selects were parked low: deselect everything at once, before any caller
         * gets to spi_init(), so no two chips share the bus for a moment */
        PORTA |= 0x02;
        PORTB |= 0x02;
        DIRB |= 0x02;               /* PB1 was parked Hi-Z input; drive NFC CS high again */
        PORTC |= 0x01;
    }
}

void pwr_off(void)
{
    uint8_t m = pwr_mask();
    if (!RAIL_HOLD())
        pwr_park_rail_pins();
    /* off level per pin = complement of its on level, within the mask */
    PORTA = (uint8_t)((PORTA & (uint8_t)~m) | ((uint8_t)~pwr_on_level() & m));
}
