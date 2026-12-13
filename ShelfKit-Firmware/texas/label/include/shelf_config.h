/**
 * @file shelf_config.h
 * @brief Build-time settings of the G1 4.4" label (texas/label)
 */

#ifndef SHELF_CONFIG_H
#define SHELF_CONFIG_H

#define SHELF_NET_ID            0x5A    /* the fleet's network id, as on the hub */

/* Check-in intervals, seconds */
#define SHELF_POLL_IDLE_S       120     /* nothing going on */
#define SHELF_POLL_ACTIVE_S     30      /* the last answer said "data follows" */
#define SHELF_POLL_MAX_S        600     /* back-off ceiling after missed polls */
#define SHELF_FIRST_POLL_S      1

/* After a POLL_RSP that says "data follows", stay in receive this long, restarted by every
 * DATA frame that arrives. */
#define SHELF_LISTEN_MS         2000

/* Draw the service screen at power-on (node id, firmware, battery, colour patches). */
#ifndef SHELF_SERVICE_SCREEN
#define SHELF_SERVICE_SCREEN    1
#endif

/* The co-processor's refresh of a full BWR frame; END waits at most this long. */
#define SHELF_REFRESH_MAX_MS    40000u

#endif /* SHELF_CONFIG_H */
