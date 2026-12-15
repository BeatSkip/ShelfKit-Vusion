/**
 * @file hal.c
 * @brief Clocks, delays, GPIO, LED charge pump and die temperature for EFR32FG22 (Ganymede)
 */

#include "hal.h"
#include "efr32fg22.h"
#include "board.h"

static uint32_t sysclk_hz = 20000000UL;   /* FSRCO reset default */
static bool     pump_on   = false;

void gpio_mode(uint8_t port, uint8_t pin, uint32_t mode, uint8_t dout)
{
    GPIO_PORT_TypeDef *p = GPIO_P(port);
    if (pin < 8u) {
        uint32_t shift = (uint32_t)pin * 4u;
        p->MODEL = (p->MODEL & ~(0xFUL << shift)) | ((mode & 0xFUL) << shift);
    } else {
        uint32_t shift = (uint32_t)(pin - 8u) * 4u;
        p->MODEH = (p->MODEH & ~(0xFUL << shift)) | ((mode & 0xFUL) << shift);
    }
    if (dout) {
        GPIO_P_SET(port)->DOUT = 1UL << pin;
    } else {
        GPIO_P_CLR(port)->DOUT = 1UL << pin;
    }
}

void gpio_set(uint8_t port, uint8_t pin)
{
    GPIO_P_SET(port)->DOUT = 1UL << pin;
}

void gpio_clr(uint8_t port, uint8_t pin)
{
    GPIO_P_CLR(port)->DOUT = 1UL << pin;
}

uint8_t gpio_get(uint8_t port, uint8_t pin)
{
    return (uint8_t)((GPIO_P(port)->DIN >> pin) & 1UL);
}

bool hal_init(void)
{
    bool hfxo_ok = false;

    /* Enable GPIO and HFXO0 bus clocks */
    CMU->CLKEN0 |= CMU_CLKEN0_GPIO | CMU_CLKEN0_HFXO0;

    /* Start the 38.4 MHz crystal and switch SYSCLK + EM01GRPACLK to it if ready */
    HFXO0->CTRL |= HFXO_CTRL_FORCEEN;
    for (uint32_t i = 0; i < 400000UL; i++) {
        if (HFXO0->STATUS & HFXO_STATUS_RDY) {
            hfxo_ok = true;
            break;
        }
    }

    if (hfxo_ok) {
        CMU->SYSCLKCTRL    = CMU_SYSCLKCTRL_CLKSEL_HFXO;
        CMU->EM01GRPACLKCTRL = CMU_EM01GRPACLK_HFXO;
        sysclk_hz = 38400000UL;
    } else {
        CMU->SYSCLKCTRL    = CMU_SYSCLKCTRL_CLKSEL_FSRCO;
        CMU->EM01GRPACLKCTRL = CMU_EM01GRPACLK_FSRCO;
        sysclk_hz = 20000000UL;
    }

    /* Park power-switched rails OFF (high = off for P-MOSFETs, low = off for NFC) */
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_PWR_PIN, GPIO_MODE_PUSHPULL, 1);
    gpio_mode(BOARD_FLASH_PWR >> 4, BOARD_FLASH_PWR & 0x0Fu, GPIO_MODE_PUSHPULL, 1);
    gpio_mode(BOARD_NFC_PWR >> 4, BOARD_NFC_PWR & 0x0Fu, GPIO_MODE_DISABLED, 0);

    /* LEDs off (active high) and charge pump pin disabled */
    gpio_mode(BOARD_LED_PORT, BOARD_LED_PIN,       GPIO_MODE_PUSHPULL, 0);
    gpio_mode(BOARD_LED_PORT, BOARD_LED_RED_PIN,   GPIO_MODE_PUSHPULL, 0);
    gpio_mode(BOARD_LED_PORT, BOARD_LED_BLUE_PIN,  GPIO_MODE_PUSHPULL, 0);
    gpio_mode(BOARD_LED_PORT, BOARD_LED_WHITE_PIN, GPIO_MODE_PUSHPULL, 0);
    gpio_mode(BOARD_LED_PUMP_PORT, BOARD_LED_PUMP_PIN, GPIO_MODE_DISABLED, 0);

    return hfxo_ok;
}

uint32_t hal_sysclk_hz(void)
{
    return sysclk_hz;
}

void delay_us(uint32_t us)
{
    if (us == 0u) {
        return;
    }
    uint32_t ticks_per_us = sysclk_hz / 1000000UL;
    /* Break into <= 200 ms chunks so 24-bit SysTick LOAD never overflows */
    while (us > 0u) {
        uint32_t chunk = (us > 200000u) ? 200000u : us;
        uint32_t load  = chunk * ticks_per_us;
        if (load > 0u) {
            load -= 1u;
        }
        SYSTICK->CTRL = 0u;
        SYSTICK->LOAD = load;
        SYSTICK->VAL  = 0u;
        SYSTICK->CTRL = SYSTICK_CTRL_CLKS | SYSTICK_CTRL_EN;
        while ((SYSTICK->CTRL & SYSTICK_CTRL_FLAG) == 0u)
            ;
        SYSTICK->CTRL = 0u;
        us -= chunk;
    }
}

void delay_ms(uint32_t ms)
{
    while (ms > 0u) {
        uint32_t chunk = (ms > 100u) ? 100u : ms;
        delay_us(chunk * 1000u);
        ms -= chunk;
    }
}

static void led_pump(bool on)
{
    if (on == pump_on) {
        return;
    }
    if (on) {
        CMU->CLKEN0 |= CMU_CLKEN0_TIMER0;
        if (TIMER0->EN & TIMER_EN_EN) {
            TIMER0->CMD = TIMER_CMD_STOP;
            while (TIMER0->STATUS & (TIMER_STATUS_RUNNING | TIMER_STATUS_SYNCBUSY))
                ;
            TIMER0->EN = 0u;
        }
        TIMER0->CFG = 0u;
        TIMER0->CC[0].CFG = TIMER_CC_CFG_MODE_PWM;
        TIMER0->EN = TIMER_EN_EN;

        uint32_t top = (sysclk_hz / 5000UL) - 1UL;   /* 5 kHz square wave */
        TIMER0->TOP = top;
        TIMER0->CC[0].OC = (top + 1UL) / 2UL;
        TIMER0->CC[0].CTRL = TIMER_CC_CTRL_CMOA_CLEAR | TIMER_CC_CTRL_COFOA_SET;

        gpio_mode(BOARD_LED_PUMP_PORT, BOARD_LED_PUMP_PIN, GPIO_MODE_PUSHPULL, 0);
        GPIO_TIMERROUTE(0)->CC0ROUTE = GPIO_ROUTE(BOARD_LED_PUMP_PORT, BOARD_LED_PUMP_PIN);
        GPIO_TIMERROUTE(0)->ROUTEEN  = GPIO_TIMER_ROUTEEN_CC0PEN;

        TIMER0->CNT = 0u;
        TIMER0->CMD = TIMER_CMD_START;
    } else {
        TIMER0->CMD = TIMER_CMD_STOP;
        while (TIMER0->STATUS & (TIMER_STATUS_RUNNING | TIMER_STATUS_SYNCBUSY))
            ;
        GPIO_TIMERROUTE(0)->ROUTEEN = 0u;
        TIMER0->EN = 0u;
        CMU->CLKEN0 &= ~CMU_CLKEN0_TIMER0;
        gpio_mode(BOARD_LED_PUMP_PORT, BOARD_LED_PUMP_PIN, GPIO_MODE_DISABLED, 0);
    }
    pump_on = on;
}

void led_set(uint8_t mask)
{
    if (mask == 0u) {
        gpio_clr(BOARD_LED_PORT, BOARD_LED_PIN);
        gpio_clr(BOARD_LED_PORT, BOARD_LED_RED_PIN);
        gpio_clr(BOARD_LED_PORT, BOARD_LED_BLUE_PIN);
        gpio_clr(BOARD_LED_PORT, BOARD_LED_WHITE_PIN);
        led_pump(false);
        return;
    }
    if (mask & LED_GREEN) gpio_set(BOARD_LED_PORT, BOARD_LED_PIN);
    else                  gpio_clr(BOARD_LED_PORT, BOARD_LED_PIN);
    if (mask & LED_RED)   gpio_set(BOARD_LED_PORT, BOARD_LED_RED_PIN);
    else                  gpio_clr(BOARD_LED_PORT, BOARD_LED_RED_PIN);
    if (mask & LED_BLUE)  gpio_set(BOARD_LED_PORT, BOARD_LED_BLUE_PIN);
    else                  gpio_clr(BOARD_LED_PORT, BOARD_LED_BLUE_PIN);
    if (mask & LED_WHITE) gpio_set(BOARD_LED_PORT, BOARD_LED_WHITE_PIN);
    else                  gpio_clr(BOARD_LED_PORT, BOARD_LED_WHITE_PIN);
    led_pump(true);
}

int16_t hal_temp_dc(void)
{
    /* EMU->TEMP bits 10:0 = Kelvin in 0.25 K steps (TEMPLSB[1:0] + TEMP[10:2]) */
    uint32_t raw_q4 = EMU->TEMP & 0x7FFUL;
    /* C = raw_q4 / 4.0 - 273.15 -> tenths of C = (raw_q4 * 10 + 2) / 4 - 2732 */
    return (int16_t)(((int32_t)raw_q4 * 10 + 2) / 4 - 2732);
}

uint16_t hal_vdd_mv(void)
{
    CMU->CLKEN0 |= CMU_CLKEN0_IADC0;
    CMU->IADCCLKCTRL = CMU_IADCCLK_FSRCO;   /* fixed 20 MHz FSRCO */

    IADC0->EN = 0u;
    /* HSCLKRATE=DIV2 (10 MHz), TIMEBASE=19 (20 cycles = 1 us at 20 MHz) */
    IADC0->CTRL = (1UL << 28) | (19UL << 16);
    /* CFG0: ANALOGGAIN=1x (2), REFSEL=VBGR 1.21V (0), OSRHS=2x (0) */
    IADC0->CFG[0].CFG   = (2UL << 12);
    IADC0->CFG[0].SCHED = 9UL;              /* 10 MHz / 10 = 1 MHz ADC clock */
    IADC0->SINGLEFIFOCFG = 0u;              /* RIGHT12, DVL=1 */
    IADC0->TRIGGER       = 0u;              /* immediate single trigger */

    IADC0->EN = IADC_EN_EN;
    IADC0->CMD = IADC_CMD_SINGLEFIFOFLUSH;
    /* PORTPOS=SUPPLY (1), PINPOS=0 (AVDD/4), PORTNEG=GND (0) */
    IADC0->SINGLE = (1UL << 12);
    IADC0->CMD = IADC_CMD_SINGLESTART;

    uint32_t raw = 0u;
    for (uint32_t g = 0; g < 200000UL; g++) {
        if (IADC0->STATUS & IADC_STATUS_SINGLEFIFODV) {
            raw = IADC0->SINGLEFIFODATA & 0xFFFUL;
            break;
        }
    }

    IADC0->EN = 0u;
    CMU->CLKEN0 &= ~CMU_CLKEN0_IADC0;

    /* AVDD/4 vs 1.21 V reference, 12-bit unsigned -> full scale 4840 mV */
    return (uint16_t)((raw * 4840UL + 2048UL) / 4096UL);
}
