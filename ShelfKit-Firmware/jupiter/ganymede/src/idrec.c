/**
 * @file idrec.c
 * @brief Persistent ShelfKit node ID and poll interval in W25Q80 sector 0x0FF000
 *
 * Record layout (10 bytes):
 *   [0..3]  'S' 'K' 'I' 'D'
 *   [4..5]  node_id (LE16)
 *   [6..7]  poll_s  (LE16, 0 = use default)
 *   [8]     reserved (0)
 *   [9]     checksum byte so sum of bytes 0..9 == 0 mod 256
 */

#include "idrec.h"
#include "spiflash.h"
#include "efr32fg22.h"

#define IDREC_LEN   10u

static uint8_t rec_check(const uint8_t b[IDREC_LEN])
{
    uint8_t sum = 0u;
    for (uint8_t i = 0; i < IDREC_LEN; i++) {
        sum = (uint8_t)(sum + b[i]);
    }
    return sum;
}

bool idrec_load(uint16_t *node_id, uint16_t *poll_s)
{
    uint8_t b[IDREC_LEN];

    spiflash_open();
    spiflash_read(IDREC_FLASH_ADDR, b, IDREC_LEN);
    spiflash_close();

    if (b[0] != 'S' || b[1] != 'K' || b[2] != 'I' || b[3] != 'D' || rec_check(b) != 0u) {
        return false;
    }
    uint16_t nid = (uint16_t)b[4] | ((uint16_t)b[5] << 8);
    uint16_t ps  = (uint16_t)b[6] | ((uint16_t)b[7] << 8);
    if (nid < 0x0002u || nid >= 0xFF00u) {
        return false;
    }
    if (node_id) *node_id = nid;
    if (poll_s)  *poll_s  = ps;
    return true;
}

bool idrec_save(uint16_t node_id, uint16_t poll_s)
{
    uint8_t b[IDREC_LEN];
    uint8_t v[IDREC_LEN];

    b[0] = 'S';
    b[1] = 'K';
    b[2] = 'I';
    b[3] = 'D';
    b[4] = (uint8_t)node_id;
    b[5] = (uint8_t)(node_id >> 8);
    b[6] = (uint8_t)poll_s;
    b[7] = (uint8_t)(poll_s >> 8);
    b[8] = 0u;
    b[9] = 0u;
    b[9] = (uint8_t)(0x100u - rec_check(b));

    spiflash_open();
    bool ok = spiflash_erase_sector(IDREC_FLASH_ADDR)
           && spiflash_page_program(IDREC_FLASH_ADDR, b, IDREC_LEN);
    if (ok) {
        spiflash_read(IDREC_FLASH_ADDR, v, IDREC_LEN);
        for (uint8_t i = 0; i < IDREC_LEN; i++) {
            if (v[i] != b[i]) {
                ok = false;
                break;
            }
        }
    }
    spiflash_close();
    return ok;
}

bool idrec_erase(void)
{
    spiflash_open();
    bool ok = spiflash_erase_sector(IDREC_FLASH_ADDR);
    spiflash_close();
    return ok;
}

uint16_t idrec_default_node(void)
{
    uint32_t lo = DEVINFO_EUI64L;
    uint32_t hi = DEVINFO_EUI64H;
    uint16_t id = (uint16_t)((lo ^ (lo >> 16) ^ hi) & 0xFFFFu);
    if (id < 0x0100u || id >= 0xFF00u) {
        id = (uint16_t)(0x1000u | (id & 0x0FFFu));
    }
    return id;
}
