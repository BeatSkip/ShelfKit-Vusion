/**
 * @file idrec.h
 * @brief Persistent ShelfKit node ID and poll interval stored in external W25Q80 SPI flash
 */

#ifndef IDREC_H
#define IDREC_H

#include <stdint.h>
#include <stdbool.h>

/* Last 4 KB sector of the 1 MB Winbond W25Q80 (0x0FF000..0x0FFFFF) */
#define IDREC_FLASH_ADDR    0x0FF000UL

/* Loads stored node_id and poll_s from SPI flash.
 * Returns true if a valid record was found. */
bool     idrec_load(uint16_t *node_id, uint16_t *poll_s);

/* Saves node_id and poll_s to SPI flash and verifies by reading back. */
bool     idrec_save(uint16_t node_id, uint16_t poll_s);

/* Erases the identity sector (factory reset). */
bool     idrec_erase(void);

/* Derives a valid initial node ID (0x0100..0xFEFF) from the chip's factory EUI-64. */
uint16_t idrec_default_node(void);

#endif /* IDREC_H */
