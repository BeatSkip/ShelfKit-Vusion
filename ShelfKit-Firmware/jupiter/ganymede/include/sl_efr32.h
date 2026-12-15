/**
 * @file sl_efr32.h
 * @brief ShelfLink link layer on top of EFR32FG22 RAIL 802.15.4
 */

#ifndef SL_EFR32_H
#define SL_EFR32_H

#include "shelflink.h"

/* Polls the RAIL receiver and drives retry/timeout deadlines; call from main loop. */
void sl_poll(void);

#endif /* SL_EFR32_H */
