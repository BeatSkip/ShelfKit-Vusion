/**
 * @file g1font.h
 * @brief 5x7 font, 5 columns per glyph, bit 0 = top row, ASCII 0x20..0x5F (upper case only).
 * A glyph cell is 6 x 8 at scale 1 (one blank column, one blank row).
 */

#ifndef G1FONT_H
#define G1FONT_H

#include <stdint.h>

#define G1_FONT_FIRST   0x20
#define G1_FONT_LAST    0x5F

extern const uint8_t __code g1_font[64][5];

#endif /* G1FONT_H */
