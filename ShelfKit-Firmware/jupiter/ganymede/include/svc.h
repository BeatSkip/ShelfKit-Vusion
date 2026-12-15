/**
 * @file svc.h
 * @brief 800x480 4-colour BWRY ShelfKit service screen for Ganymede (0 framebuffer RAM)
 */

#ifndef SVC_H
#define SVC_H

#include <stdint.h>
#include <stdbool.h>
#include "epd_bwry.h"

struct svc_params {
    uint16_t node_id;
    uint8_t  net_id;
    uint8_t  channel;
    uint16_t vdd_mv;
    int16_t  temp_dc;
    const char *state;
};

/* Renders the upright 800x480 BWRY service screen directly into the E2741QS0B3 panel. */
bool svc_draw(const struct svc_params *p, struct epd_info *out);

#endif /* SVC_H */
