/**
 * @file svc.h
 * @brief The G1 4.4" service screen: a display list drawn at power-on
 *
 * The CC2510 has 4 KB of RAM for a 400 x 300 x 2-plane picture (30 KB), so the screen is
 * not a bitmap: it is a list of filled rectangles and text items (svc_layout.h), rendered
 * one line at a time while it streams to the display co-processor. Later items paint over
 * earlier ones; every pixel ends up white, black or red.
 *
 * Coordinates: x 0..399 left to right, y 0..299 top to bottom, panel in landscape.
 * Text: the 5x7 font of g1font.h (upper case, digits, . - / : = and a few more), a cell of
 * 6 x 8 pixels times `scale`; the last column/row of a cell is blank.
 */

#ifndef SVC_H_INCLUDED
#define SVC_H_INCLUDED

#include <stdint.h>

#define SVC_W           400
#define SVC_H           300

/* op */
#define SVC_FILL        1       /* filled rectangle x, y, w, h                          */
#define SVC_TEXT        2       /* text at x, y; w = scale (1..8), h = align             */

/* colour */
#define SVC_WHITE       0
#define SVC_BLACK       1
#define SVC_RED         2

/* align, for SVC_TEXT (in h): x is the left edge, the centre or the right edge */
#define SVC_LEFT        0
#define SVC_CENTER      1
#define SVC_RIGHT       2

/* var, for SVC_TEXT: 0 = the literal text, otherwise a value filled in at boot */
#define SVC_VAR_NONE    0
#define SVC_VAR_NODE    1       /* node id, 4 hex digits          "8A3F"        */
#define SVC_VAR_FW      2       /* firmware version               "1.1.0-56"    */
#define SVC_VAR_VDD     3       /* battery voltage                "2.97V"       */
#define SVC_VAR_NET     4       /* network id, 2 hex digits       "5A"          */
#define SVC_VAR_CHAN    5       /* radio channel and frequency    "CH125 2425MHZ" */
#define SVC_VAR_STATE   6       /* link state at draw time        "NOT PAIRED"  */
#define SVC_VAR_MAX_LEN 14      /* longest value of any variable */

struct svc_item {
    uint8_t op;
    uint8_t colour;
    uint16_t x, y, w, h;
    uint8_t var;
    const char __code *text;    /* SVC_TEXT with SVC_VAR_NONE; ignored otherwise (use 0) */
};

/* Value of an SVC_VAR_* field, copied (at most SVC_VAR_MAX_LEN characters). */
void svc_set_var(uint8_t var, const char *s);

/* Wakes the co-processor, streams the screen and waits for the refresh. Returns a G1_*
 * code; *refresh_ms gets how long the refresh took. Takes ~20 s, blocking. */
uint8_t svc_draw(uint16_t __xdata *refresh_ms);

#endif /* SVC_H_INCLUDED */
