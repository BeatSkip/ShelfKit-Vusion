/**
 * @file ble_gatt.h
 * @brief L2CAP, ATT and the ShelfKit GATT service on top of ble_ll (plain C, main loop only)
 *
 * The service is described in ShelfKit-Portable/PROTOCOL.md.
 */
#ifndef BLE_GATT_H
#define BLE_GATT_H

#include <stdint.h>
#include <stdbool.h>

#define GATT_MTU            247u
#define GATT_MSG_MAX        (GATT_MTU - 3u)     /* longest message in one write */
#define GATT_INFO_LEN       20u
#define GATT_STATUS_LEN     8u

/* 5348454C-464B-4954-8000-0000000000xx ("SHELFKIT" in ASCII), little endian; byte 0 is xx: */
#define GATT_UUID_SERVICE   0x01u
#define GATT_UUID_INFO      0x02u
#define GATT_UUID_MESSAGE   0x03u
#define GATT_UUID_STATUS    0x04u
extern const uint8_t gatt_uuid_base[16];

struct gatt_app {
    const char *name;                                       /* GAP device name */
    void (*read_info)(uint8_t out[GATT_INFO_LEN]);
    void (*read_status)(uint8_t out[GATT_STATUS_LEN]);
    void (*message)(const uint8_t *data, uint8_t len);      /* a write to the message value */
};

void gatt_reset(const struct gatt_app *app);    /* at every new connection */
bool gatt_poll(void);                           /* handles at most one ATT PDU; true if it did */
bool gatt_notify_status(void);                  /* false: no room or not subscribed */
bool gatt_subscribed(void);

#endif /* BLE_GATT_H */
