/**
 * @file startup.c
 * @brief Cortex-M33 vector table and reset handler for the EFR32FG22 (64 device IRQs)
 *
 * Wires the radio IRQ handlers provided by Silicon Labs librail_efr32xg22_gcc_release.a
 * and BURTC_IRQHandler for low-power wakeups.
 */

#include <stdint.h>

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
extern int main(void);

void Reset_Handler(void);
void Default_Handler(void);

void Default_Handler(void)
{
    for (;;)
        ;
}

void NMI_Handler(void)          __attribute__((weak, alias("Default_Handler")));
void HardFault_Handler(void)    __attribute__((weak, alias("Default_Handler")));
void MemManage_Handler(void)    __attribute__((weak, alias("Default_Handler")));
void BusFault_Handler(void)     __attribute__((weak, alias("Default_Handler")));
void UsageFault_Handler(void)   __attribute__((weak, alias("Default_Handler")));
void SecureFault_Handler(void)  __attribute__((weak, alias("Default_Handler")));
void SVC_Handler(void)          __attribute__((weak, alias("Default_Handler")));
void DebugMon_Handler(void)     __attribute__((weak, alias("Default_Handler")));
void PendSV_Handler(void)       __attribute__((weak, alias("Default_Handler")));
void SysTick_Handler(void)      __attribute__((weak, alias("Default_Handler")));

/* Device IRQs used by BURTC and Silicon Labs RAIL */
void BURTC_IRQHandler(void)     __attribute__((weak, alias("Default_Handler")));
void EMUDG_IRQHandler(void)     __attribute__((weak, alias("Default_Handler")));
void AGC_IRQHandler(void)       __attribute__((weak, alias("Default_Handler")));
void BUFC_IRQHandler(void)      __attribute__((weak, alias("Default_Handler")));
void FRC_PRI_IRQHandler(void)   __attribute__((weak, alias("Default_Handler")));
void FRC_IRQHandler(void)       __attribute__((weak, alias("Default_Handler")));
void MODEM_IRQHandler(void)     __attribute__((weak, alias("Default_Handler")));
void PROTIMER_IRQHandler(void)  __attribute__((weak, alias("Default_Handler")));
void RAC_RSM_IRQHandler(void)   __attribute__((weak, alias("Default_Handler")));
void RAC_SEQ_IRQHandler(void)   __attribute__((weak, alias("Default_Handler")));
void RDMAILBOX_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void RFSENSE_IRQHandler(void)   __attribute__((weak, alias("Default_Handler")));
void PRORTC_IRQHandler(void)    __attribute__((weak, alias("Default_Handler")));
void SYNTH_IRQHandler(void)     __attribute__((weak, alias("Default_Handler")));

#define DEVICE_IRQS 64

typedef void (*vector)(void);

__attribute__((section(".vectors"), used))
const vector vectors[16 + DEVICE_IRQS] = {
    (vector)(uintptr_t)&_estack,
    Reset_Handler,
    NMI_Handler,
    HardFault_Handler,
    MemManage_Handler,
    BusFault_Handler,
    UsageFault_Handler,
    SecureFault_Handler,
    0, 0, 0,
    SVC_Handler,
    DebugMon_Handler,
    0,
    PendSV_Handler,
    SysTick_Handler,
    [16 +  0 ... 16 + 17] = Default_Handler,
    [16 + 18]             = BURTC_IRQHandler,
    [16 + 19 ... 16 + 28] = Default_Handler,
    [16 + 29]             = EMUDG_IRQHandler,
    [16 + 30]             = Default_Handler,
    [16 + 31]             = AGC_IRQHandler,
    [16 + 32]             = BUFC_IRQHandler,
    [16 + 33]             = FRC_PRI_IRQHandler,
    [16 + 34]             = FRC_IRQHandler,
    [16 + 35]             = MODEM_IRQHandler,
    [16 + 36]             = PROTIMER_IRQHandler,
    [16 + 37]             = RAC_RSM_IRQHandler,
    [16 + 38]             = RAC_SEQ_IRQHandler,
    [16 + 39]             = RDMAILBOX_IRQHandler,
    [16 + 40]             = RFSENSE_IRQHandler,
    [16 + 41]             = PRORTC_IRQHandler,
    [16 + 42]             = SYNTH_IRQHandler,
    [16 + 43 ... 16 + 63] = Default_Handler,
};

void Reset_Handler(void)
{
    uint32_t *src = &_sidata;
    uint32_t *dst;

    for (dst = &_sdata; dst < &_edata;)
        *dst++ = *src++;
    for (dst = &_sbss; dst < &_ebss;)
        *dst++ = 0;

    /* Point VTOR at this image's vector table (0x00004000 behind bootloader) */
    *(volatile uint32_t *)0xE000ED08u = (uint32_t)(uintptr_t)vectors;
    /* Enable FPU (CPACR: CP10 + CP11 full access) — RAIL is compiled with hard FP */
    *(volatile uint32_t *)0xE000ED88u |= (0xFu << 20);
    __asm volatile ("dsb\n isb");

    main();
    for (;;)
        ;
}
