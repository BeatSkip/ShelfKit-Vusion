/**
 * @file cc_flash.h
 * @brief CC2510F32 internal flash: page erase and DMA word writes (SWRS055G 12.3)
 *
 * 32 pages of 1 KB at 0x0000..0x7FFF; erase 20 ms; writes go in 16-bit words, so the
 * address and the length must be even, and a write can only clear bits. Both run with
 * interrupts off and use DMA channel 0 (saved and restored): keep the radio idle meanwhile.
 * Clock: 26 MHz crystal (FWT).
 */

#ifndef CC_FLASH_H
#define CC_FLASH_H

#include <stdint.h>

void cc_flash_erase_page(uint8_t page);
void cc_flash_write(uint16_t addr, const uint8_t __xdata *src, uint8_t len);

#endif /* CC_FLASH_H */
