/**
 * @file pm.c
 * @brief CC2510 power mode 2 between check-ins, see pm.h
 *
 * Follows TI's documented sequence (research notes in Documentation/ses-imagotag-g1-4.4.md):
 * - SWRZ014D issue 1 ("part may hang in power mode"): enter PM2 from the HS RC oscillator
 *   with the 26 MHz crystal powered down and the flash cache off, and write SLEEP through a
 *   DMA block transfer started right before PCON.IDLE, so SLEEP.MODE is cleared on wake.
 * - SWRZ014D issue 3 (XOSC_STB can assert early): a fixed delay before switching back to
 *   the crystal instead of trusting XOSC_STB alone.
 * - SWRS055G 12.8: sleep timer reset at WOR_RES = 0, two 32 kHz edges, then WOR_RES = 3
 *   (1 s per EVENT0 count). CLKCON.OSC32K comes back as 1 after PM2 and is cleared again.
 * - PM2 loses XRAM 0xFDA2..0xFEFF (the project links with --xram-size 3490) and the radio's
 *   FSCAL3..1: the caller re-runs cc_rf_init() after waking.
 */

#include <stdint.h>
#include "cc_hal.h"
#include "pm.h"

static uint8_t __xdata pm2_buf[7] = {0x06, 0x06, 0x06, 0x06, 0x06, 0x06, 0x04};
static uint8_t __xdata pm2_dma[8];

void pm_st_isr(void) __interrupt(ST_VECTOR)
{
    STIF = 0;                           /* CPU flag first, then the module flag */
    WORIRQ = 0x10;                      /* EVENT0_FLAG = 0, EVENT0_MASK stays 1 */
    SLEEP &= (uint8_t)~0x03;            /* in case the event beat PCON.IDLE */
}

static void to_rcosc(void)
{
    SLEEP &= (uint8_t)~0x04;            /* both high-speed oscillators on */
    while (!(SLEEP & 0x20))             /* HFRC_STB */
        ;
    CLKCON = (uint8_t)((CLKCON & 0x80) | 0x49);    /* OSC = 1 (HS RC), TICKSPD/CLKSPD 13 MHz */
    while (!(CLKCON & 0x40))
        ;
    SLEEP |= 0x04;                      /* the crystal off (OSC_PD powers down the unused one) */
}

static void to_xosc(void)
{
    volatile uint16_t i;

    SLEEP &= (uint8_t)~0x04;
    for (i = 0; i < 1500; i++)          /* > 1 ms at 13 MHz: well past the 250 us start-up */
        ;
    while (!(SLEEP & 0x40))
        ;
    CLKCON = (uint8_t)(CLKCON & 0x80);  /* OSC = 0, 26 MHz */
    while (CLKCON & 0x40)
        ;
    SLEEP |= 0x04;
}

void pm_init(void)
{
    to_rcosc();
    CLKCON &= (uint8_t)~0x80;           /* OSC32K = 0: the 32.768 kHz crystal (only on HS RC) */
    to_xosc();
    cc_delay_ms(500);                   /* the 32 kHz crystal needs ~400 ms; no status bit */
}

uint16_t tag_sleep_s(uint16_t seconds)
{
    uint8_t ien0, ien1, ien2, t, dh, dl;

    if (!seconds)
        return 0;

    to_rcosc();
    CLKCON &= (uint8_t)~0x80;

    ien0 = IEN0;
    ien1 = IEN1;
    ien2 = IEN2;
    IEN0 = 0;
    IEN1 = 0;
    IEN2 = 0;
    STIF = 0;
    WORIRQ = 0x10;
    STIE = 1;
    EA = 1;

    dh = DMA0CFGH;
    dl = DMA0CFGL;
    DMAARM = 0x81;                      /* abort channel 0 only */
    pm2_dma[0] = (uint8_t)((uint16_t)pm2_buf >> 8);
    pm2_dma[1] = (uint8_t)(uint16_t)pm2_buf;
    pm2_dma[2] = 0xDF;                  /* X_SLEEP */
    pm2_dma[3] = 0xBE;
    pm2_dma[4] = 0x00;                  /* VLEN = 0 */
    pm2_dma[5] = 0x07;                  /* LEN = 7 */
    pm2_dma[6] = 0x20;                  /* byte, block mode, no trigger */
    pm2_dma[7] = 0x42;                  /* SRCINC +1, DESTINC 0, high priority */
    DMA0CFGH = (uint8_t)((uint16_t)pm2_dma >> 8);
    DMA0CFGL = (uint8_t)(uint16_t)pm2_dma;
    DMAARM = 0x01;

    WORCTRL = 0x04;                     /* WOR_RESET, WOR_RES = 0 (reserved bits 000) */
    t = WORTIME0;
    while (t == WORTIME0)
        ;
    t = WORTIME0;
    while (t == WORTIME0)
        ;
    WORCTRL = 0x03;                     /* WOR_RES = 3: one EVENT0 count = 1 s */
    WOREVT1 = (uint8_t)(seconds >> 8);
    WOREVT0 = (uint8_t)seconds;

    MEMCTR |= 0x02;                     /* flash cache off */
    SLEEP = 0x06;                       /* OSC_PD = 1, MODE = PM2 */
    __asm
        nop
        nop
        nop
    __endasm;
    if (SLEEP & 0x03) {
        __asm
            mov     0xD7, #0x01         ; DMAREQ: start channel 0 (writes SLEEP on wake)
            nop
            orl     0x87, #0x01         ; PCON.IDLE: enter PM2
            nop
        __endasm;
    }
    MEMCTR &= (uint8_t)~0x02;

    while (!(SLEEP & 0x20))
        ;
    CLKCON &= (uint8_t)~0x80;           /* OSC32K is back at 1 after PM2 */
    STIE = 0;
    DMA0CFGH = dh;
    DMA0CFGL = dl;
    IEN0 = ien0;
    IEN1 = ien1;
    IEN2 = ien2;
    to_xosc();
    return seconds;
}
