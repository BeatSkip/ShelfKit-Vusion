/**
 * @file svc_layout.h
 * @brief Display list for the G1 4.4" (400 x 300) power-on service screen
 *
 * Included by the service-screen renderer after svc.h. Every coordinate lies
 * within 0..399 x 0..299 (including text extents at SVC_VAR_MAX_LEN = 14
 * characters for variable-length fields). Only non-empty glyphs from g1font.c
 * (A-Z, 0-9, space, ! - . / : = _) are used, at scale >= 2 for legibility.
 */

#ifndef SVC_LAYOUT_H
#define SVC_LAYOUT_H

#include "svc.h"

static const struct svc_item __code svc_layout[] = {
    /* Outer 2 px black frame */
    { SVC_FILL, SVC_BLACK,   0,   0, 400,   2, SVC_VAR_NONE, 0 },
    { SVC_FILL, SVC_BLACK,   0, 298, 400,   2, SVC_VAR_NONE, 0 },
    { SVC_FILL, SVC_BLACK,   0,   2,   2, 296, SVC_VAR_NONE, 0 },
    { SVC_FILL, SVC_BLACK, 398,   2,   2, 296, SVC_VAR_NONE, 0 },

    /* Top orientation mark */
    { SVC_FILL, SVC_BLACK, 198,   5,   4,   2, SVC_VAR_NONE, 0 },
    { SVC_FILL, SVC_BLACK, 195,   7,  10,   2, SVC_VAR_NONE, 0 },
    { SVC_FILL, SVC_BLACK, 192,   9,  16,   2, SVC_VAR_NONE, 0 },
    { SVC_TEXT, SVC_BLACK, 200,  14,   2, SVC_CENTER, SVC_VAR_NONE, "TOP" },

    /* Red ShelfKit header banner */
    { SVC_FILL, SVC_RED,    10,  32, 380,  32, SVC_VAR_NONE, 0 },
    { SVC_TEXT, SVC_WHITE,  22,  38,   3, SVC_LEFT,   SVC_VAR_NONE, "SHELFKIT" },
    { SVC_TEXT, SVC_WHITE, 378,  41,   2, SVC_RIGHT,  SVC_VAR_NONE, "SERVICE LABEL" },

    /* Hero identity: wireless node id (left) and link state badge (right) */
    { SVC_TEXT, SVC_BLACK, 106,  70,   2, SVC_CENTER, SVC_VAR_NONE,  "WIRELESS ID" },
    { SVC_TEXT, SVC_BLACK, 106,  90,   8, SVC_CENTER, SVC_VAR_NODE,  0 },
    { SVC_TEXT, SVC_BLACK, 301,  70,   2, SVC_CENTER, SVC_VAR_NONE,  "LINK STATE" },
    { SVC_FILL, SVC_BLACK, 212, 100, 178,  36, SVC_VAR_NONE, 0 },
    { SVC_TEXT, SVC_WHITE, 301, 111,   2, SVC_CENTER, SVC_VAR_STATE, 0 },

    /* Section and 2x2 telemetry grid dividers */
    { SVC_FILL, SVC_BLACK,  10, 153, 380,   2, SVC_VAR_NONE, 0 },
    { SVC_FILL, SVC_BLACK, 200, 159,   1,  78, SVC_VAR_NONE, 0 },
    { SVC_FILL, SVC_BLACK,  10, 197, 380,   1, SVC_VAR_NONE, 0 },
    { SVC_FILL, SVC_BLACK,  10, 241, 380,   2, SVC_VAR_NONE, 0 },

    /* Telemetry top-left: firmware */
    { SVC_TEXT, SVC_RED,    14, 160,   2, SVC_LEFT,   SVC_VAR_NONE, "FIRMWARE" },
    { SVC_TEXT, SVC_BLACK,  14, 177,   2, SVC_LEFT,   SVC_VAR_FW,   0 },

    /* Telemetry top-right: battery voltage */
    { SVC_TEXT, SVC_RED,   212, 160,   2, SVC_LEFT,   SVC_VAR_NONE, "BATTERY" },
    { SVC_TEXT, SVC_BLACK, 212, 177,   2, SVC_LEFT,   SVC_VAR_VDD,  0 },

    /* Telemetry bottom-left: network id */
    { SVC_TEXT, SVC_RED,    14, 204,   2, SVC_LEFT,   SVC_VAR_NONE, "NETWORK ID" },
    { SVC_TEXT, SVC_BLACK,  14, 221,   2, SVC_LEFT,   SVC_VAR_NET,  0 },

    /* Telemetry bottom-right: radio channel */
    { SVC_TEXT, SVC_RED,   212, 204,   2, SVC_LEFT,   SVC_VAR_NONE, "RADIO CHANNEL" },
    { SVC_TEXT, SVC_BLACK, 212, 221,   2, SVC_LEFT,   SVC_VAR_CHAN, 0 },

    /* Colour test patches (black / white / red) and panel model */
    { SVC_FILL, SVC_BLACK,  14, 250,  36,  22, SVC_VAR_NONE, 0 },
    { SVC_FILL, SVC_BLACK,  54, 250,  36,  22, SVC_VAR_NONE, 0 },
    { SVC_FILL, SVC_WHITE,  56, 252,  32,  18, SVC_VAR_NONE, 0 },
    { SVC_FILL, SVC_RED,    94, 250,  36,  22, SVC_VAR_NONE, 0 },
    { SVC_TEXT, SVC_BLACK, 138, 254,   2, SVC_LEFT,   SVC_VAR_NONE, "B/W/R" },
    { SVC_TEXT, SVC_BLACK, 386, 254,   2, SVC_RIGHT,  SVC_VAR_NONE, "G1 4.4" },

    /* Bottom orientation mark */
    { SVC_FILL, SVC_BLACK, 192, 283,  16,   2, SVC_VAR_NONE, 0 },
    { SVC_FILL, SVC_BLACK, 195, 285,  10,   2, SVC_VAR_NONE, 0 },
    { SVC_FILL, SVC_BLACK, 198, 287,   4,   2, SVC_VAR_NONE, 0 },
};

#define SVC_LAYOUT_N (sizeof svc_layout / sizeof svc_layout[0])

#endif /* SVC_LAYOUT_H */
