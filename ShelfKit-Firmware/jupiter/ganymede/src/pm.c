/**
 * @file pm.c
 * @brief BURTC 1024 Hz monotonic clock and EM1/EM2 low-power sleep (Ganymede / EFR32FG22)
 */

#include "pm.h"
#include "efr32fg22.h"
#include "shelf_config.h"

static volatile uint8_t burtc_woke = 0u;

static inline void burtc_sync(void)
{
    while (BURTC->SYNCBUSY != 0u)
        ;
}

void BURTC_IRQHandler(void)
{
    uint32_t flags = BURTC->IF;
    BURTC_CLR->IF = flags;
    BURTC->IEN = 0u;
    burtc_woke = 1u;
}

void pm_init(void)
{
    CMU->CLKEN0 |= CMU_CLKEN0_LFRCO | CMU_CLKEN0_BURTC;
    CMU->EM4GRPACLKCTRL = CMU_EM4GRPACLK_LFRCO;

    BURTC->EN = 0u;
    burtc_sync();
    BURTC->CFG = BURTC_CFG_CNTPRESC_DIV32;  /* 32768 / 32 = 1024 Hz */
    BURTC->EN  = BURTC_EN_EN;
    burtc_sync();
    BURTC->CNT = 0u;
    BURTC_CLR->IF = 0xFFFFFFFFUL;
    BURTC->IEN = 0u;
    BURTC->CMD = BURTC_CMD_START;
    burtc_sync();

    nvic_clear(BURTC_IRQn);
    nvic_enable(BURTC_IRQn);
}

uint32_t pm_ms(void)
{
    uint32_t ticks = BURTC->CNT;
    return (uint32_t)(((uint64_t)ticks * 1000ULL) >> 10);
}

/* Sleeps for a number of 1/1024 s ticks; returns the ticks that passed. */
static inline uint32_t sleep_ticks(uint32_t ticks)
{
    uint32_t start = BURTC->CNT;
    uint32_t target = start + ticks;

    burtc_woke = 0u;
    BURTC_CLR->IF = BURTC_IF_COMP;
    BURTC->COMP = target;
    burtc_sync();
    BURTC->IEN = BURTC_IEN_COMP;
    nvic_clear(BURTC_IRQn);
    nvic_enable(BURTC_IRQn);

#if GANYMEDE_EM1_SLEEP
    SCB_SCR &= ~SCB_SCR_SLEEPDEEP;
#else
    /* Switch SYSCLK to FSRCO and release HFXO FORCEEN so HFXO shuts off cleanly in EM2 */
    CMU->SYSCLKCTRL      = CMU_SYSCLKCTRL_CLKSEL_FSRCO;
    CMU->EM01GRPACLKCTRL = CMU_EM01GRPACLK_FSRCO;
    HFXO0->CTRL         &= ~HFXO_CTRL_FORCEEN;
    SCB_SCR             |= SCB_SCR_SLEEPDEEP;
#endif

    while (!burtc_woke) {
        __asm volatile ("dsb\n wfi\n isb");
    }

#if !GANYMEDE_EM1_SLEEP
    SCB_SCR &= ~SCB_SCR_SLEEPDEEP;
    HFXO0->CTRL |= HFXO_CTRL_FORCEEN;
    for (uint32_t i = 0; i < 400000UL; i++) {
        if (HFXO0->STATUS & HFXO_STATUS_RDY) {
            CMU->SYSCLKCTRL      = CMU_SYSCLKCTRL_CLKSEL_HFXO;
            CMU->EM01GRPACLKCTRL = CMU_EM01GRPACLK_HFXO;
            break;
        }
    }
#endif

    return BURTC->CNT - start;
}

uint32_t pm_sleep_s(uint16_t seconds)
{
    if (seconds == 0u) {
        return 0u;
    }
    return (sleep_ticks((uint32_t)seconds << 10) + 512u) >> 10;
}

#if SHELF_PORTABLE
uint32_t pm_sleep_ms(uint16_t ms)
{
    uint32_t ticks = ((uint32_t)ms << 10) / 1000u;
    return (sleep_ticks(ticks < 2u ? 2u : ticks) * 1000u) >> 10;
}
#endif

void pm_chip_reset(void)
{
    __asm volatile ("dsb");
    SCB_AIRCR = SCB_AIRCR_SYSRESET;
    for (;;)
        ;
}
