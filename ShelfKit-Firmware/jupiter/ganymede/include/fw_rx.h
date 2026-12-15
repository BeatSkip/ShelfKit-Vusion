/**
 * @file fw_rx.h
 * @brief 24-bit OTA firmware receiver for Ganymede (W25Q80 staging + EFR32FG22 bootloader)
 */

#ifndef FW_RX_H
#define FW_RX_H

#include <stdint.h>
#include <stdbool.h>

/* Resets any in-progress OTA transfer (safe to call on abort or timeout). */
void fw_rx_abort(void);

/* Returns true if an OTA firmware transfer is currently active. */
bool fw_rx_active(void);

/* Handles SM_OP_FW_BEGIN24: erases W25Q80 staging header + image sectors. */
bool fw_rx_begin24(const uint8_t *m, uint8_t len);

/* Handles SM_OP_FW_CHUNK24: streams bytes into W25Q80, updates CRC-32 & SKBD scan. */
bool fw_rx_chunk24(const uint8_t *m, uint8_t len);

/* Handles SM_OP_FW_END: flushes tail, verifies length + CRC-32 + SKBD + vectors,
 * commits 'GOTA' header to W25Q80. Returns true when ready to reboot into bootloader. */
bool fw_rx_end(void);

#endif /* FW_RX_H */
