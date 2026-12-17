/**
 * @file portable.h
 * @brief ShelfKit Portable: Bluetooth LE between the tag's check-ins (Ganymede)
 *
 * The tag keeps checking in with a hub as always. The time it would spend asleep is cut into
 * PORTABLE_ADV_MS slices with one BLE advertising event each, so a phone can connect at any
 * moment. While a phone is connected the tag does not check in with the hub.
 */
#ifndef PORTABLE_H
#define PORTABLE_H

#include <stdint.h>
#include <stdbool.h>

#ifndef PORTABLE_ADV_MS
#define PORTABLE_ADV_MS         1000u           /* advertising interval */
#endif
#define PORTABLE_IDLE_S         60u             /* drop a phone that says nothing for this long */

enum { PORTABLE_IDLE = 0, PORTABLE_RECEIVING = 1, PORTABLE_REFRESHING = 2 };

struct portable_status {
    uint8_t  phase;                             /* PORTABLE_* */
    uint8_t  result;                            /* 0xFF none yet, 0 rejected, 1 shown, 2 panel timeout */
    uint16_t refresh_ds;                        /* duration of that refresh, 0.1 s */
    uint8_t  refused;                           /* messages not allowed over Bluetooth */
};

struct portable_app {
    void (*message)(const uint8_t *m, uint8_t len);
    void (*work)(void);                         /* runs after every message: long jobs */
    void (*closed)(void);                       /* the phone is gone */
    uint16_t node_id, vdd_mv;
    int8_t   temp_c;
    struct portable_status status;
};

/* Replaces pm_sleep_s() between check-ins. Returns the seconds spent asleep; *active_ms gets
 * the time spent awake with a phone. */
uint32_t portable_sleep_s(uint16_t seconds, struct portable_app *app, uint32_t *active_ms);

/* Tells the phone that app->status changed. */
void     portable_notify(void);

#endif /* PORTABLE_H */
