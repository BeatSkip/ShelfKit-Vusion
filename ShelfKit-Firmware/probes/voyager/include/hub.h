/**
 * @file hub.h
 * @brief One ShelfKit hub (the host line protocol of probes/galileo and probes/mariner) on one radio
 *        and one USB serial port
 */

#ifndef HUB_H
#define HUB_H

#include <stdbool.h>
#include <stdint.h>
#include "link.h"
#include "shelfmsg.h"

#define HUB_PREARM_SLOTS    32  /* keep equal to PREARM_SLOTS in ShelfKit-Server shelfkit/app.py */
#define HUB_BLK_MAX_FRAMES  16
#define HUB_BLK_MAX_BYTES   (3 + HUB_BLK_MAX_FRAMES * (1 + SL_MAX_PAYLOAD) + 1)
#define HUB_LINE_MAX        (1 + 2 * HUB_BLK_MAX_BYTES + 2)

struct hub {
    uint8_t itf;                /* CDC port */
    struct radio *radio;
    struct link link;
    bool radio_ok;

    uint8_t rsp[SM_RSP_LEN];
    uint8_t delay_hint;
    uint8_t led_on;             /* G0 / G1 */
    uint16_t prearmed[HUB_PREARM_SLOTS];
    uint16_t armed_src;
    uint8_t armed_seq;
    uint32_t last_poll_ms;      /* for the activity LED */

    char line[HUB_LINE_MAX];
    unsigned line_len;
    bool line_overflow;
    uint8_t cmd_buf[2 + SL_MAX_PAYLOAD + 1];
    uint16_t cmd_dst;

    uint8_t blk_raw[HUB_BLK_MAX_BYTES];
    uint16_t blk_off[HUB_BLK_MAX_FRAMES];
    uint8_t blk_len[HUB_BLK_MAX_FRAMES];
    uint8_t blk_n, blk_i, blk_att;
    bool blk_active;
    uint16_t blk_dst;
};

/* Brings the radio up and prints the banner. Returns false when the radio did not answer;
 * the hub then still answers P / V on its port and says "radio init failed". */
bool hub_init(struct hub *h, uint8_t itf, struct radio *r);
void hub_task(struct hub *h);
void hub_banner(struct hub *h);

#endif /* HUB_H */
