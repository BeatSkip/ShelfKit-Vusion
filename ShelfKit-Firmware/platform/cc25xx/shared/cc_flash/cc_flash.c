/**
 * @file cc_flash.c
 * @brief CC2510 flash erase/write, see cc_flash.h
 *
 * The erase and the DMA write are started from two small stubs in SRAM (code space
 * 0xF000+), so nothing is fetched from flash while it is busy, and the rule that the
 * FCTL.WRITE instruction must sit on an even address in flash does not apply.
 * Sources: SWRS055G 12.3 and 12.5, SWRA124 3.1.10 (FWT), TI SWRC117 flash_dma.c.
 */

#include <stdint.h>
#include "cc_hal.h"
#include "cc_flash.h"

#define FWT_26MHZ       0x23            /* 21000 * 26 MHz / 16e9 = 34.1 */

static uint8_t __xdata desc[8];

static uint8_t __xdata stub_erase[10] = {
    0x43, 0xAE, 0x01,                   /* ORL FCTL, #0x01      ERASE         */
    0x00,                               /* NOP                  (required)    */
    0xE5, 0xAE,                         /* MOV A, FCTL                        */
    0x20, 0xE7, 0xFB,                   /* JB ACC.7, -5         while BUSY    */
    0x22                                /* RET                                */
};

static uint8_t __xdata stub_write[15] = {
    0x43, 0xAE, 0x02,                   /* ORL FCTL, #0x02      WRITE (DMA)   */
    0xE5, 0xD1,                         /* MOV A, DMAIRQ                      */
    0x30, 0xE0, 0xFB,                   /* JNB ACC.0, -5        until DMAIF0  */
    0xE5, 0xAE,                         /* MOV A, FCTL                        */
    0x54, 0xC0,                         /* ANL A, #0xC0         BUSY | SWBSY  */
    0x70, 0xFA,                         /* JNZ -6                             */
    0x22                                /* RET                                */
};

typedef void (*stub_fn)(void);

void cc_flash_erase_page(uint8_t page)
{
    uint8_t ea = EA;

    EA = 0;
    while (FCTL & 0x80)
        ;
    FWT = FWT_26MHZ;
    FADDRH = (uint8_t)(page << 1);
    FADDRL = 0;
    ((stub_fn)(uint16_t)stub_erase)();
    EA = ea;
}

void cc_flash_write(uint16_t addr, const uint8_t __xdata *src, uint8_t len)
{
    uint8_t ea = EA, dh = DMA0CFGH, dl = DMA0CFGL;

    if (!len || (len & 1) || (addr & 1))
        return;
    EA = 0;
    while (FCTL & 0x80)
        ;
    DMAARM = 0x81;                      /* abort channel 0 only */
    desc[0] = (uint8_t)((uint16_t)src >> 8);
    desc[1] = (uint8_t)(uint16_t)src;
    desc[2] = 0xDF;                     /* X_FWDATA */
    desc[3] = 0xAF;
    desc[4] = 0;                        /* VLEN = 0 */
    desc[5] = len;
    desc[6] = 0x12;                     /* byte, single, trigger 18 = FLASH */
    desc[7] = 0x42;                     /* SRCINC +1, DESTINC 0, high priority */
    DMA0CFGH = (uint8_t)((uint16_t)desc >> 8);
    DMA0CFGL = (uint8_t)(uint16_t)desc;
    FWT = FWT_26MHZ;
    FADDRH = (uint8_t)(addr >> 9);
    FADDRL = (uint8_t)((addr >> 1) & 0xFF);
    DMAIRQ = (uint8_t)~0x01;
    DMAARM = 0x01;
    ((stub_fn)(uint16_t)stub_write)();
    DMAIRQ = (uint8_t)~0x01;
    DMA0CFGH = dh;
    DMA0CFGL = dl;
    EA = ea;
}
