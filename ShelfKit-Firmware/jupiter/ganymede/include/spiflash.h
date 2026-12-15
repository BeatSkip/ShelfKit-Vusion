/**
 * @file spiflash.h
 * @brief External 1 MB SPI NOR flash driver on USART1 (Ganymede / RFRTx026D)
 */

#ifndef SPIFLASH_H
#define SPIFLASH_H

#include <stdint.h>
#include <stdbool.h>

void spiflash_open(void);
void spiflash_close(void);

/* Reads the 3-byte JEDEC ID (0x9F: manufacturer, memory type, capacity). */
void spiflash_jedec_id(uint8_t id[3]);

/* Reads `len` bytes starting at 24-bit `addr`. */
void spiflash_read(uint32_t addr, uint8_t *buf, uint32_t len);

/* Erases one 4 KB sector containing `addr`. Returns true on success. */
bool spiflash_erase_sector(uint32_t addr);

/* Programs up to 256 bytes within a single page. Returns true on success. */
bool spiflash_page_program(uint32_t addr, const uint8_t *buf, uint32_t len);

#endif /* SPIFLASH_H */
