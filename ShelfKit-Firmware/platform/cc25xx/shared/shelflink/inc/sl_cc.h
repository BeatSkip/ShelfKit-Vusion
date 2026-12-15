/**
 * @file sl_cc.h
 * @brief What the CC2510 port of shelflink adds to common/shelflink/inc/shelflink.h
 *
 * The Axsem engine delivers radio events and timeouts through wtimer callbacks; the CC2510
 * has neither, so the main loop drives the link instead: call sl_poll() on every pass.
 * It receives (and answers DATA with an ACK), runs the retry/back-off timers and calls the
 * on_rx / on_done handlers given to sl_init(), all in main-loop context.
 *
 * sl_init() returns 0, or SL_ERR_RADIO when the CC2510 radio did not identify itself.
 */

#ifndef SL_CC_H
#define SL_CC_H

#include "shelflink.h"

void sl_poll(void);

#endif /* SL_CC_H */
