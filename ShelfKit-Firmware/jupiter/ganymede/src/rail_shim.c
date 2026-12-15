/**
 * @file rail_shim.c
 * @brief Minimal 9-function emlib/core shim required by librail_efr32xg22_gcc_release.a
 *
 * Keeps the Ganymede build self-contained without pulling in the full Gecko SDK.
 * Matches Gecko SDK v4.4.1 em_cmu.c / em_system.c / em_core.c ABI for EFR32xG22.
 */

#include <stdint.h>
#include <stdbool.h>
#include "efr32fg22.h"
#include "hal.h"

typedef uint32_t CORE_irqState_t;

typedef struct {
    uint8_t minor;
    uint8_t major;
    uint8_t family;
} SYSTEM_ChipRevision_TypeDef;

CORE_irqState_t CORE_EnterAtomic(void)
{
    uint32_t primask;
    __asm volatile ("mrs %0, primask\n cpsid i" : "=r"(primask) :: "memory");
    return primask;
}

void CORE_ExitAtomic(CORE_irqState_t irqState)
{
    if (irqState == 0u) {
        __asm volatile ("cpsie i" ::: "memory");
    }
}

CORE_irqState_t CORE_EnterCritical(void)
{
    return CORE_EnterAtomic();
}

void CORE_ExitCritical(CORE_irqState_t irqState)
{
    CORE_ExitAtomic(irqState);
}

void CMU_ClockEnable(uint32_t clock, bool enable)
{
    uint32_t reg_id = (clock >> 5) & 0x3UL;
    uint32_t mask   = 1UL << (clock & 0x1FUL);

    if (reg_id == 1UL) {
        if (enable) CMU_CLKEN0_SET = mask;
        else        CMU_CLKEN0_CLR = mask;
    } else if (reg_id == 2UL) {
        if (enable) CMU_CLKEN1_SET = mask;
        else        CMU_CLKEN1_CLR = mask;
    } else if (reg_id == 3UL) {
        if (enable) CMU_CRYPTOACCCLKCTRL_SET = mask;
        else        CMU_CRYPTOACCCLKCTRL_CLR = mask;
    }
}

void SYSTEM_ChipRevisionGet(SYSTEM_ChipRevision_TypeDef *rev)
{
    CMU_CLKEN0_SET = CMU_CLKEN0_SYSCFG;
    uint32_t chiprev = SYSCFG_CHIPREV;
    rev->major  = (uint8_t)(chiprev & 0x3FUL);
    rev->family = (uint8_t)((chiprev >> 6) & 0x3FUL);
    rev->minor  = (uint8_t)((chiprev >> 12) & 0xFFUL);
}

uint32_t SystemHFXOClockGet(void)
{
    return 38400000UL;
}

uint32_t SystemSYSCLKGet(void)
{
    return hal_sysclk_hz();
}

uint32_t SystemHFRCODPLLClockGet(void)
{
    return 19000000UL;
}
