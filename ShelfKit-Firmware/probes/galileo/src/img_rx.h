/**
 * @file img_rx.h
 * @brief Receives an image from the hub (SM_OP_IMG_* in shelfmsg.h) straight into the e-paper
 */

#ifndef IMG_RX_H
#define IMG_RX_H

#include <libmftypes.h>

/* Feeds one image message (the host's D line). Returns IMG_RX_OK, IMG_RX_PENDING for an END
 * whose refresh has started (its answer comes from img_rx_poll()), IMG_RX_BUSY while a refresh
 * is still running, or IMG_RX_BAD for anything that is not an image message. */
#define IMG_RX_BAD      0
#define IMG_RX_OK       1
#define IMG_RX_PENDING  2
#define IMG_RX_BUSY     3
uint8_t img_rx_data(const uint8_t __xdata *payload, uint8_t len);

/* Call from the main loop: steps a running refresh. Prints "img done ..." and then the END's
 * "OK img" when the panel has finished (or the wait ran out), so the host still gets its
 * answer when the image is on the glass, while the radio kept working all along. */
void img_rx_poll(void);

/* 1 while a transfer is running (and the last piece arrived less than ~10 s ago).
 * The tag keeps its own polls quiet meanwhile so they do not collide with the hub. */
uint8_t img_rx_active(void);

#endif /* IMG_RX_H */
