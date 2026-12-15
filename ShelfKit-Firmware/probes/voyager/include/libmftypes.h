/**
 * @file libmftypes.h
 * @brief Stand-in for the Axsem libmf type header, so common/shelflink builds on the RP2350
 *
 * The shared ShelfLink code is written for SDCC on an 8051 and marks its buffers __xdata /
 * __code. On a Cortex-M every address space is the same, so the keywords vanish.
 */

#ifndef LIBMFTYPES_H
#define LIBMFTYPES_H

#include <stdint.h>

#define __xdata
#define __data
#define __idata
#define __pdata
#define __code

#endif /* LIBMFTYPES_H */
