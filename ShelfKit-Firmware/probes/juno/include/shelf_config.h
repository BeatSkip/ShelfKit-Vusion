#ifndef SHELF_CONFIG_H
#define SHELF_CONFIG_H

/* Radio identity, as on the other hubs. The CC2531 hub speaks IEEE 802.15.4 (see
 * cc_rf.h, CC253X): it serves EFR32 tags such as the V300 7.4" BWRY, not the CC2510 or
 * Axsem fleets. */
#define SHELF_NODE_ID       0x0001u     /* the hub is always SL_NODE_HUB */
#define SHELF_NET_ID        0x5A        /* 802.15.4 PAN id CC_RF_PAN_BASE | 0x5A = 0x535A */

#ifndef SHELF_HUB_LED
#define SHELF_HUB_LED       0           /* no green flash per check-in; G1 turns it on */
#endif

/* ── TI CC2531 USB dongle (CC2531EMK) ─────────────────────────────────────
 * The host link is the CC2531's own USB (CDC-ACM, usb_cdc.c); D+ pull-up on P1_0.
 * LEDs: green P0_0 lights when low, red P1_1 when high. Buttons S1 P1_2, S2 P1_3 (unused). */
#define HUB_LED_NONE        0xFF
#ifndef HUB_LED_GREEN
#define HUB_LED_GREEN       0x00        /* port << 4 | bit: P0_0 */
#endif
#ifndef HUB_LED_RED
#define HUB_LED_RED         0x11        /* P1_1 */
#endif
#ifndef HUB_LED_ACTIVE_HIGH
#define HUB_LED_ACTIVE_HIGH 1
#endif
#define HUB_LED_GREEN_LOW               /* green only: 0 = lit */
#define HUB_LED_PULSE_MS    50
#define HUB_LED_BOOT_MS     250
#define HUB_LED_QUIET                   /* green at start-up, red for a fault, else dark */
#define HUB_LED_FAULT_MS    1000

#endif /* SHELF_CONFIG_H */
