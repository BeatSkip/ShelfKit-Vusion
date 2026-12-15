/**
 * @file idrec.h
 * @brief The tag's identity and settings, kept in the CC2510's last flash page
 */

#ifndef IDREC_H
#define IDREC_H

#include <stdint.h>

/* Node id from the record, or 0 when there is none (first boot, after a wipe). */
uint16_t idrec_node(void);
/* Stored check-in interval in seconds, or 0 for the built-in default. */
uint16_t idrec_poll_s(void);

/* Rewrites the record (page erase + write, ~20 ms, interrupts off). Radio must be idle:
 * the write uses DMA channel 0. Returns 1 when the read-back matches. */
uint8_t idrec_save(uint16_t node, uint16_t poll_s);

/* Erases the record: the next boot picks a new random id. */
void idrec_erase(void);

#endif /* IDREC_H */
