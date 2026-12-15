/**
 * @file fw_rx.c
 * @brief 24-bit OTA firmware receiver for Ganymede (W25Q80 staging + EFR32FG22 bootloader)
 *
 * Receives SM_OP_FW_BEGIN24 / SM_OP_FW_CHUNK24 / SM_OP_FW_END over ShelfLink:
 *   - BEGIN24 erases the staging header sector (0x000000) first so a crash mid-transfer
 *     leaves no valid magic, then erases all 4 KB sectors needed from 0x001000.
 *   - CHUNK24 buffers incoming bytes into a 256-byte page buffer, updating IEEE CRC-32
 *     and scanning for the 'SKBD' board marker across chunk boundaries. Duplicate
 *     retransmits (off < got) are silently ignored.
 *   - END flushes the final partial page, verifies exact length, IEEE CRC-32, 'SKBD'
 *     marker for SHELF_BOARD_ID, and Cortex-M vector table at 0x001000, then commits
 *     the 'GOTA' header atomically to 0x000000.
 */

#include <libmftypes.h>
#include "fw_rx.h"
#include "efr32_ota.h"
#include "spiflash.h"
#include "shelfmsg.h"
#include "shelfboard.h"

static uint8_t  active;
static uint32_t total;
static uint32_t got;
static uint32_t crc_calc;
static uint32_t crc_want;

static uint8_t  bd_state;
static uint8_t  bd_id;

static uint8_t  page_buf[256];
static uint32_t page_base;      /* offset inside image of page_buf[0] */
static uint16_t page_fill;

static void board_scan(const uint8_t *p, uint8_t len)
{
    while (len--) {
        uint8_t c = *p++;
        if (bd_state >= 6u) {
            return;
        }
        if (bd_state == 4u) {
            bd_id = c;
            bd_state = 5u;
            continue;
        }
        if (bd_state == 5u) {
            bd_state = (c == (uint8_t)~bd_id && bd_id == SHELF_BOARD_ID) ? 6u : 0u;
            continue;
        }
        uint8_t want = (bd_state == 0u) ? 's' : (bd_state == 1u) ? 'k' : (bd_state == 2u) ? 'b' : 'd';
        if ((uint8_t)(c ^ 0x20u) == want) {
            bd_state++;
        } else {
            bd_state = ((uint8_t)(c ^ 0x20u) == 's') ? 1u : 0u;
        }
    }
}

static bool flush_page(void)
{
    if (page_fill == 0u) {
        return true;
    }
    bool ok = spiflash_page_program(EFR32_OTA_IMG_ADDR + page_base, page_buf, page_fill);
    page_base += page_fill;
    page_fill  = 0u;
    return ok;
}

void fw_rx_abort(void)
{
    if (active) {
        spiflash_close();
    }
    active    = 0u;
    total     = 0u;
    got       = 0u;
    page_fill = 0u;
}

bool fw_rx_active(void)
{
    return active != 0u;
}

bool fw_rx_begin24(const uint8_t *m, uint8_t len)
{
    if (len < 8u) {
        return false;
    }
    fw_rx_abort();

    uint32_t img_len = (uint32_t)m[1] | ((uint32_t)m[2] << 8) | ((uint32_t)m[3] << 16);
    uint32_t crc     = (uint32_t)m[4] | ((uint32_t)m[5] << 8)
                     | ((uint32_t)m[6] << 16) | ((uint32_t)m[7] << 24);
    if (img_len < 256UL || img_len > EFR32_APP_MAX) {
        return false;
    }

    spiflash_open();

    /* Erase staging header first so an aborted update can never look committed */
    if (!spiflash_erase_sector(EFR32_OTA_HDR_ADDR)) {
        spiflash_close();
        return false;
    }

    uint32_t sectors = (img_len + EFR32_OTA_SECTOR_SIZE - 1UL) / EFR32_OTA_SECTOR_SIZE;
    for (uint32_t s = 0; s < sectors; s++) {
        if (!spiflash_erase_sector(EFR32_OTA_IMG_ADDR + s * EFR32_OTA_SECTOR_SIZE)) {
            spiflash_close();
            return false;
        }
    }

    total     = img_len;
    got       = 0u;
    crc_calc  = 0xFFFFFFFFUL;
    crc_want  = crc;
    bd_state  = 0u;
    bd_id     = 0u;
    page_base = 0u;
    page_fill = 0u;
    active    = 1u;
    return true;
}

bool fw_rx_chunk24(const uint8_t *m, uint8_t len)
{
    if (!active || len <= SM_FW_HDR24) {
        return false;
    }
    uint32_t off = (uint32_t)m[1] | ((uint32_t)m[2] << 8) | ((uint32_t)m[3] << 16);
    uint8_t  n   = (uint8_t)(len - SM_FW_HDR24);

    if (off < got) {
        /* Duplicate retransmit of an already accepted chunk */
        return true;
    }
    if (off != got || off + n > total) {
        fw_rx_abort();
        return false;
    }

    const uint8_t *src = &m[SM_FW_HDR24];
    crc_calc = efr32_crc32_update(crc_calc, src, n);
    board_scan(src, n);

    uint8_t pos = 0u;
    while (pos < n) {
        uint16_t space = (uint16_t)(sizeof(page_buf) - page_fill);
        uint16_t take  = (uint16_t)(n - pos);
        if (take > space) {
            take = space;
        }
        for (uint16_t i = 0; i < take; i++) {
            page_buf[page_fill++] = src[pos++];
        }
        if (page_fill == sizeof(page_buf)) {
            if (!flush_page()) {
                fw_rx_abort();
                return false;
            }
        }
    }

    got += n;
    return true;
}

bool fw_rx_end(void)
{
    if (!active) {
        return false;
    }
    if (!flush_page()) {
        fw_rx_abort();
        return false;
    }
    if (got != total || (~crc_calc) != crc_want || bd_state != 6u) {
        fw_rx_abort();
        return false;
    }

    /* Sanity-check the staged Cortex-M vector table at EFR32_OTA_IMG_ADDR */
    uint8_t vt[8];
    spiflash_read(EFR32_OTA_IMG_ADDR, vt, sizeof(vt));
    uint32_t sp    = (uint32_t)vt[0] | ((uint32_t)vt[1] << 8)
                   | ((uint32_t)vt[2] << 16) | ((uint32_t)vt[3] << 24);
    uint32_t reset = (uint32_t)vt[4] | ((uint32_t)vt[5] << 8)
                   | ((uint32_t)vt[6] << 16) | ((uint32_t)vt[7] << 24);
    if (sp < EFR32_SRAM_BASE || sp > EFR32_SRAM_END || (sp & 3UL) != 0u
        || reset < EFR32_APP_BASE || reset >= (EFR32_APP_BASE + EFR32_APP_MAX)
        || (reset & 1UL) == 0u) {
        fw_rx_abort();
        return false;
    }

    /* Commit the 'GOTA' staging header atomically last */
    struct efr32_ota_hdr hdr;
    hdr.magic     = EFR32_OTA_MAGIC;
    hdr.length    = total;
    hdr.crc32     = crc_want;
    hdr.board_id  = SHELF_BOARD_ID;
    hdr.board_inv = (uint8_t)(~SHELF_BOARD_ID);
    hdr.flags     = 0u;
    hdr.hdr_crc32 = efr32_crc32((const uint8_t *)&hdr, 16u);

    bool ok = spiflash_page_program(EFR32_OTA_HDR_ADDR, (const uint8_t *)&hdr, sizeof(hdr));
    spiflash_close();
    active = 0u;
    return ok;
}
