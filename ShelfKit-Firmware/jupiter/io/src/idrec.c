/**
 * @file idrec.c
 * @brief Identity record in flash page 31 (0x7C00), see idrec.h
 *
 * The CC2510's lock bits live in a separate information page, so erasing page 31 is safe.
 * Record: 'S' 'K' 'I' 'D', node id (LE), poll seconds (LE).
 */

#include <stdint.h>
#include "cc_flash.h"
#include "idrec.h"

#define IDREC_PAGE      31
#define IDREC_ADDR      0x7C00u
#define IDREC_LEN       8

static const uint8_t __code *const rec = (const uint8_t __code *)IDREC_ADDR;
static uint8_t __xdata buf[IDREC_LEN];

static uint8_t valid(void)
{
    return rec[0] == 'S' && rec[1] == 'K' && rec[2] == 'I' && rec[3] == 'D';
}

uint16_t idrec_node(void)
{
    return valid() ? (uint16_t)rec[4] | ((uint16_t)rec[5] << 8) : 0;
}

uint16_t idrec_poll_s(void)
{
    return valid() ? (uint16_t)rec[6] | ((uint16_t)rec[7] << 8) : 0;
}

void idrec_erase(void)
{
    cc_flash_erase_page(IDREC_PAGE);
}

uint8_t idrec_save(uint16_t node, uint16_t poll_s)
{
    uint8_t i;

    buf[0] = 'S';
    buf[1] = 'K';
    buf[2] = 'I';
    buf[3] = 'D';
    buf[4] = (uint8_t)node;
    buf[5] = (uint8_t)(node >> 8);
    buf[6] = (uint8_t)poll_s;
    buf[7] = (uint8_t)(poll_s >> 8);
    cc_flash_erase_page(IDREC_PAGE);
    cc_flash_write(IDREC_ADDR, buf, IDREC_LEN);
    for (i = 0; i < IDREC_LEN; i++)
        if (rec[i] != buf[i])
            return 0;
    return 1;
}
