/**
 * @file shelf_config.h
 * @brief Build-time settings of the Ganymede 7.4" BWRY label (jupiter/ganymede)
 */

#ifndef SHELF_CONFIG_H
#define SHELF_CONFIG_H

#define SHELF_NET_ID            0x5Au   /* fleet network id -> 802.15.4 PAN 0x535A */

/* Check-in intervals, seconds */
#define SHELF_POLL_IDLE_S       120u    /* nothing going on */
#define SHELF_POLL_ACTIVE_S     15u     /* hub said "data follows" */
#define SHELF_POLL_MAX_S        600u    /* back-off ceiling after missed polls */
#define SHELF_FIRST_POLL_S      1u

/* Listening window after a POLL_RSP with SM_CMD_DATA (restarted on every DATA frame) */
#define SHELF_LISTEN_MS         2500u

/* Draw the ShelfKit service screen on power-on (0 to skip during fast bench tests) */
#ifndef SHELF_SERVICE_SCREEN
#define SHELF_SERVICE_SCREEN    1
#endif

/* Set to 1 to stay in EM1 during sleep (keeps SWD attach effortless while bench testing);
 * 0 enters EM2 deep sleep with BURTC wakeup for battery operation. */
#ifndef GANYMEDE_EM1_SLEEP
#define GANYMEDE_EM1_SLEEP      0
#endif

#endif /* SHELF_CONFIG_H */
