#ifndef SHELF_CONFIG_H
#define SHELF_CONFIG_H

/* Radio identity, as on the Axsem hub. The CC2510 hub and its tags share the PHY in
 * platform/cc25xx/shared/cc_rf (2.4 GHz, CC_RF_CHANNEL); they cannot hear the 868 MHz Axsem fleet. */
#define SHELF_NODE_ID       0x0001u     /* the hub is always SL_NODE_HUB */
#define SHELF_NET_ID        0x5A

/* Green activity flashes; the host switches them with G0 / G1. */
#ifndef SHELF_HUB_LED
#define SHELF_HUB_LED       1
#endif

/* ── the USB adapter ──────────────────────────────────────────────────────
 * The host link is a UART at 115200 8N1 into the adapter's USB-serial chip:
 *   CC_UART 0: USART0 alt. 1, TX P0_3, RX P0_2   (default)
 *   CC_UART 1: USART1 alt. 2, TX P1_6, RX P1_7
 * set with -DCC_UART=1 in sdcc-project.json "defines" if the adapter is wired that way.
 *
 * LEDs: pin and polarity per colour. Unused colours point at HUB_LED_NONE.
 * TODO(adapter): confirm against the actual board (defaults: TI-style P1_0 / P1_1). */
#define HUB_LED_NONE        0xFF
#ifndef HUB_LED_GREEN
#define HUB_LED_GREEN       0x10        /* port << 4 | bit: P1_0 */
#endif
#ifndef HUB_LED_RED
#define HUB_LED_RED         0x11        /* P1_1 */
#endif
#ifndef HUB_LED_ACTIVE_HIGH
#define HUB_LED_ACTIVE_HIGH 1
#endif
#define HUB_LED_PULSE_MS    50
#define HUB_LED_BOOT_MS     250

#endif /* SHELF_CONFIG_H */
