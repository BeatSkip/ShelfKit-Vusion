/**
 * @file efr32_ota.h
 * @brief Shared flash map & W25Q80 staging header for EFR32FG22 OTA bootloader + app
 *
 * Internal flash (EFR32FG22C121F256, 256 KB, 8 KB pages):
 *   0x00000000..0x00003FFF  (16 KB, 2 pages)   Bootloader (platform/efr32xg22/bootloader)
 *   0x00004000..0x0003FFFF  (240 KB, 30 pages) Application (jupiter/ganymede)
 *
 * External W25Q80 SPI flash (1 MB, 4 KB sectors):
 *   0x000000..0x000FFF      (4 KB)             OTA staging header (written last, atomic commit)
 *   0x001000..0x03FFFF      (252 KB)           OTA staged application binary
 *   0x0FF000..0x0FFFFF      (4 KB)             Persistent ShelfKit identity record ('SKID')
 */

#ifndef EFR32_OTA_H
#define EFR32_OTA_H

#include <stdint.h>

#define EFR32_APP_BASE          0x00004000UL
#define EFR32_APP_MAX           0x0003C000UL    /* 240 KB */
#define EFR32_FLASH_PAGE_SIZE   8192UL          /* 8 KB MSC erase page on FG22 */
#define EFR32_SRAM_BASE         0x20000000UL
#define EFR32_SRAM_END          0x20008000UL    /* 32 KB SRAM */

#define EFR32_OTA_HDR_ADDR      0x000000UL
#define EFR32_OTA_IMG_ADDR      0x001000UL
#define EFR32_OTA_SECTOR_SIZE   4096UL          /* W25Q80 4 KB sector */
#define EFR32_OTA_MAGIC         0x41544F47UL    /* "GOTA" little-endian */

struct efr32_ota_hdr {
    uint32_t magic;         /* EFR32_OTA_MAGIC */
    uint32_t length;        /* app binary size in bytes (256..EFR32_APP_MAX) */
    uint32_t crc32;         /* IEEE 802.3 CRC-32 of the staged app binary */
    uint8_t  board_id;      /* SHELF_BOARD_* (0x13 for Ganymede) */
    uint8_t  board_inv;     /* (uint8_t)~board_id */
    uint16_t flags;         /* reserved (0) */
    uint32_t hdr_crc32;     /* IEEE 802.3 CRC-32 of bytes [0..15] */
};

/* Incremental IEEE 802.3 CRC-32 (pass crc = 0xFFFFFFFFUL initially, invert at end). */
static inline uint32_t efr32_crc32_update(uint32_t crc, const uint8_t *data, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (uint8_t b = 0; b < 8u; b++) {
            crc = (crc & 1UL) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
        }
    }
    return crc;
}

static inline uint32_t efr32_crc32(const uint8_t *data, uint32_t len)
{
    return ~efr32_crc32_update(0xFFFFFFFFUL, data, len);
}

#endif /* EFR32_OTA_H */
