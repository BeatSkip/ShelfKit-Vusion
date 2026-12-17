/**
 * @file portable.c
 * @brief ShelfKit Portable: advertising, the phone session and the GATT values (see portable.h)
 */
#include "portable.h"
#include "ble_gatt.h"
#include "ble_ll.h"
#include "ble_radio.h"
#include "board.h"
#include "eco_rx.h"
#include "efr32fg22.h"
#include "pm.h"
#include "libmftypes.h"
#include "shelfboard.h"
#include "shelfver.h"
#include <string.h>

static struct portable_app *app;
static struct ble_adv gap;
static char name[16];
static uint32_t last_msg;
static uint8_t  notify_due;

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

/* ── GATT values (PROTOCOL.md) ──────────────────────────────────────────── */

static void read_info(uint8_t p[GATT_INFO_LEN])
{
    memset(p, 0, GATT_INFO_LEN);
    p[0] = 1u;                                  /* protocol version */
    p[1] = SHELF_BOARD_ID;
    put16(&p[2], app->node_id);
    p[4] = shelf_fw_info[SHELF_FW_INFO_MAJOR];
    p[5] = shelf_fw_info[SHELF_FW_INFO_MINOR];
    p[6] = shelf_fw_info[SHELF_FW_INFO_PATCH];
    p[7] = shelf_fw_info[SHELF_FW_INFO_BLO];
    p[8] = shelf_fw_info[SHELF_FW_INFO_BHI];
    put16(&p[9],  BOARD_EPD_HEIGHT);            /* upright: 800 x 480 */
    put16(&p[11], BOARD_EPD_WIDTH);
    p[13] = BOARD_EPD_COLOURS;
    put16(&p[14], app->vdd_mv);
    p[16] = (uint8_t)app->temp_c;
    put16(&p[17], ECO_POOL_SIZE);
}

static void read_status(uint8_t p[GATT_STATUS_LEN])
{
    memset(p, 0, GATT_STATUS_LEN);
    p[0] = app->status.phase;
    p[1] = app->status.result;
    put16(&p[2], app->status.refresh_ds);
    p[4] = app->status.refused;
}

static void on_message(const uint8_t *m, uint8_t len)
{
    last_msg = pm_ms();
    app->message(m, len);
}

static const struct gatt_app gatt = { name, read_info, read_status, on_message };

void portable_notify(void)
{
    notify_due = gatt_notify_status() ? 0u : 1u;
}

/* ── advertising data ───────────────────────────────────────────────────── */

static void build_gap(void)
{
    static const char hex[] = "0123456789ABCDEF";
    uint32_t lo = DEVINFO_EUI64L, hi = DEVINFO_EUI64H;

    memcpy(name, "Ganymede-0000", 14);
    for (uint8_t i = 0; i < 4u; i++) {
        name[9u + i] = hex[(app->node_id >> (12u - 4u * i)) & 0xFu];
    }

    /* a static random address that stays the same for this chip */
    put16(&gap.addr[0], (uint16_t)lo);
    put16(&gap.addr[2], (uint16_t)(lo >> 16));
    put16(&gap.addr[4], (uint16_t)(hi >> 16));
    gap.addr[5] |= 0xC0u;

    uint8_t *p = gap.adv, n = 0u;
    p[n++] = 2u;  p[n++] = 0x01u; p[n++] = 0x06u;           /* general discoverable, LE only */
    p[n++] = 17u; p[n++] = 0x07u;                           /* complete list of 128-bit services */
    memcpy(&p[n], gatt_uuid_base, 16);
    p[n] = GATT_UUID_SERVICE;
    n = (uint8_t)(n + 16u);
    p[n++] = 8u;  p[n++] = 0xFFu;                           /* manufacturer data, test id 0xFFFF */
    p[n++] = 0xFFu; p[n++] = 0xFFu;
    p[n++] = 'S'; p[n++] = 'K';
    p[n++] = SHELF_BOARD_ID;
    put16(&p[n], app->node_id);
    gap.adv_len = (uint8_t)(n + 2u);

    uint8_t k = (uint8_t)strlen(name);
    gap.rsp[0] = (uint8_t)(k + 1u);
    gap.rsp[1] = 0x09u;                                     /* complete local name */
    memcpy(&gap.rsp[2], name, k);
    gap.rsp_len = (uint8_t)(k + 2u);
}

/* ── the phone session ──────────────────────────────────────────────────── */

static void session(void)
{
    gatt_reset(&gatt);
    notify_due = 0u;
    last_msg   = pm_ms();
    uint32_t bye = 0u;

    while (ble_radio_connected()) {
        bool busy = gatt_poll();
        if (busy) {
            app->work();
        }
        if (notify_due) {
            portable_notify();
        }
        ble_radio_tick();
        if ((uint32_t)(pm_ms() - last_msg) > PORTABLE_IDLE_S * 1000u) {
            if (!bye) {
                ll_terminate();
                bye = pm_ms() | 1u;
            }
        }
        if (!busy) {                            /* RAIL's interrupt is the next thing to do */
            __asm volatile ("dsb\n wfi\n isb");
        }
    }
    app->closed();
}

uint32_t portable_sleep_s(uint16_t seconds, struct portable_app *a, uint32_t *active_ms)
{
    uint32_t asleep_ms = 0u, t0 = pm_ms();
    uint32_t span = (uint32_t)seconds * 1000u;

    app = a;
    *active_ms = 0u;
    build_gap();
    if (ble_radio_start(&gap) != 0u) {
        ble_radio_stop();
        return pm_sleep_s(seconds);             /* no Bluetooth, but the tag carries on */
    }
    while ((uint32_t)(pm_ms() - t0) < span) {
        if (ble_radio_advertise()) {
            uint32_t s0 = pm_ms();
            session();
            *active_ms += pm_ms() - s0;
            break;                              /* check in with the hub right away */
        }
        /* 0..15 ms of jitter, so two tags do not keep colliding */
        asleep_ms += pm_sleep_ms((uint16_t)(PORTABLE_ADV_MS + (pm_ms() & 15u)));
    }
    ble_radio_stop();
    return (asleep_ms + 500u) / 1000u;
}
