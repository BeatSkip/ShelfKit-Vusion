/**
 * @file main.c
 * @brief ShelfKit tag firmware for Ganymede (SES-imagotag V300 7.4" BWRY, EFR32FG22)
 *
 * Full check-in cycle matching jupiter/europa and jupiter/io over IEEE 802.15.4
 * (RAIL ch 25, PAN 0x535A -> probes/juno CC2531 hub):
 *
 *   boot      clocks (38.4 MHz HFXO), BURTC 1024 Hz, W25Q80 ID record, RAIL radio,
 *             optional service screen (SHELF_SERVICE_SCREEN)
 *   POLL      to hub 0x0001 (extended SM_POLL_EXT5_LEN on reset & periodically)
 *   listen    when POLL_RSP carries SM_CMD_DATA, stay in RX for SHELF_LISTEN_MS
 *             (restarted on every DATA frame)
 *   sleep     radio IDLE, BURTC wakeup in EM2 (or EM1 when GANYMEDE_EM1_SLEEP=1)
 *
 * Image transfer supports both:
 *   - Uncompressed 2bpp BWRY streamed straight to panel 0x10:
 *       plane 0 (48,000 B, rows 0..399) + plane 1 (48,000 B, rows 400..799)
 *   - Multi-colour ECO chain coding (SM_OP_IMG_ZCHUNK / SM_OP_IMG_ZEND):
 *       native multi-colour (ColorPaletteSize = N, N=3 for BWRY) or per-plane N=1,
 *       decoded in 16-row bands and interleaved to 2bpp BWRY on SM_OP_IMG_END.
 *
 * Also implements SM_OP_SET_ID, SM_OP_SET_POLL, SM_OP_WIPE, SM_OP_FLASH_DUMP
 * (W25Q80 SPI flash + SM_DUMP_NFC for NTAG I2C), and SM_OP_NFC_WRITE.
 */

#include <libmftypes.h>
#include "board.h"
#include "shelf_config.h"
#include "hal.h"
#include "pm.h"
#include "spiflash.h"
#include "idrec.h"
#include "nfc.h"
#include "epd_bwry.h"
#include "eco_rx.h"
#include "fw_rx.h"
#include "svc.h"
#include "rf_rail.h"
#include "sl_efr32.h"
#include "shelflink.h"
#include "shelfmsg.h"
#include "shelfver.h"
#include "shelfboard.h"
#if SHELF_PORTABLE
#include "portable.h"
#endif

#define HW_DIAG_MAGIC       0x534B4447UL    /* "SKDG" */
#define BWRY_HALF_BYTES     48000u          /* 480 * 400 * 2 / 8 */

struct hw_diag {
    uint32_t        magic;
    uint32_t        step;               /* 1=hal, 2=flash/id, 3=nfc, 4=radio, 5=svc, 6=running */
    uint32_t        sysclk_hz;
    uint8_t         hfxo_ok;
    uint8_t         radio_err;
    int16_t         temp_dc;
    uint16_t        vdd_mv;
    uint16_t        node_id;
    uint8_t         flash_jedec[3];
    uint8_t         nfc_ok;
    uint8_t         nfc_uid[7];
    uint8_t         pad1;
    struct epd_info epd;
    uint32_t        polls_sent;
    uint32_t        polls_ok;
    uint32_t        data_rx;
    int8_t          last_rssi;
    uint8_t         last_attempts;
    uint8_t         phase;
    uint8_t         pad2;
};

__attribute__((used))
volatile struct hw_diag ganymede_diag;

enum { PH_POLL = 0, PH_WAIT = 1, PH_LISTEN = 2, PH_SLEEP = 3 };

static uint16_t node_id;
static uint16_t poll_s = SHELF_POLL_IDLE_S;
static uint32_t uptime_s;
static uint32_t awake_t0;
static uint32_t last_ext_s;

/* Battery & energy budget accounting (EFR32FG22 + 7.4" BWRY, ~2400 mAh 4x CR2450 pack) */
static uint32_t sleep_total_s;
static uint32_t active_total_ms;
static uint32_t epd_refreshes;
static uint16_t vdd_rest_mv;
static uint8_t  vdd_sag_q8 = 0xFFu;

static uint8_t  last_attempts;
static int8_t   last_rssi;
static uint8_t  fails;
static uint8_t  want_ext = 1u;
static uint8_t  poll_buf[SM_POLL_EXT5_LEN];

static uint8_t  phase;
static uint16_t next_s;
static uint32_t listen_t0;

/* Image reception state */
enum { IMG_NONE = 0, IMG_RAW = 1, IMG_ECO = 2 };
static uint8_t  img_mode;
static uint8_t  img_plane;
static uint16_t img_off;
static uint8_t  img_end_due;
static uint8_t  ota_reboot_due;
static uint32_t ota_reboot_t0;
static uint8_t  img_st = 0xFFu;         /* SM_IMG_ST_*, 0xFF=none yet */
static uint16_t img_ds;
static uint8_t  img_told;               /* this transfer's failure is already in img_st */

/* Pending SPI flash / NFC dump state (handled from main loop so replies pace cleanly) */
static uint8_t  dump_active;
static uint8_t  dump_is_nfc;
static uint32_t dump_addr;
static uint16_t dump_rem;
static uint8_t  dump_pkt[SM_DUMP_HDR + SM_DUMP_CHUNK];

static uint16_t vdd_to_q8(uint16_t mv)
{
    /* ShelfKit POLL reports supply voltage as volts * 256 */
    return (uint16_t)(((uint32_t)mv * 256UL + 500UL) / 1000UL);
}

static int8_t safe_temp_c(void)
{
    int16_t tc = hal_temp_dc() / 10;
    if (tc < -40) tc = -40;
    if (tc > 85)  tc = 85;
    return (int8_t)tc;
}

/* ── Image transfer ─────────────────────────────────────────────────────── */

/* Not shown: the next poll tells the hub why. Only the first reason of a transfer counts,
 * what follows it is the rest of the same image. */
static void img_failed(uint8_t why)
{
    if (!img_told) {
        img_told = 1u;
        img_st   = why;
        img_ds   = 0u;
    }
    want_ext = 1u;
}

static void img_abort(void)
{
    if (img_mode == IMG_RAW) {
        epd_stream_abort();
    }
    img_mode    = IMG_NONE;
    img_end_due = 0u;
    img_failed(SM_IMG_ST_BROKEN);
}

static void img_begin(void)
{
    if (img_mode != IMG_NONE) {
        img_abort();
    }
    eco_reset();
    img_told    = 0u;
    img_mode    = IMG_NONE;     /* first CHUNK selects RAW, first ZCHUNK selects ECO */
    img_plane   = 0u;
    img_off     = 0u;
    img_end_due = 0u;
}

static void img_raw_chunk(const uint8_t *m, uint8_t len)
{
    if (len <= SM_IMG_HDR) {
        return;
    }
    uint8_t  plane = m[1];
    uint16_t off   = (uint16_t)m[2] | ((uint16_t)m[3] << 8);
    uint8_t  n     = (uint8_t)(len - SM_IMG_HDR);

    if (img_mode == IMG_NONE) {
        if (plane != 0u || off != 0u) {
            img_abort();
            return;
        }
        struct epd_info info;
        if (!epd_stream_begin(safe_temp_c(), &info)) {
            ganymede_diag.epd = info;
            img_failed(SM_IMG_ST_NONE);
            img_abort();
            return;
        }
        ganymede_diag.epd = info;
        img_mode  = IMG_RAW;
        img_plane = 0u;
        img_off   = 0u;
    } else if (img_mode != IMG_RAW) {
        img_abort();
        return;
    }

    if (plane != img_plane || off != img_off || (uint32_t)off + n > BWRY_HALF_BYTES) {
        img_abort();
        return;
    }

    epd_stream_write(&m[SM_IMG_HDR], n);
    img_off = (uint16_t)(img_off + n);
    if (img_off == BWRY_HALF_BYTES && img_plane == 0u) {
        img_plane = 1u;
        img_off   = 0u;
    }
}

static void img_eco_chunk(const uint8_t *m, uint8_t len)
{
    if (len <= SM_IMG_HDR) {
        return;
    }
    uint8_t  plane = m[1];
    uint16_t off   = (uint16_t)m[2] | ((uint16_t)m[3] << 8);
    uint8_t  n     = (uint8_t)(len - SM_IMG_HDR);

    if (img_mode == IMG_NONE) {
        img_mode = IMG_ECO;
    } else if (img_mode != IMG_ECO) {
        img_abort();
        return;
    }

    if (!eco_chunk(plane, off, &m[SM_IMG_HDR], n)) {
        img_abort();
    }
}

static void img_eco_end_plane(const uint8_t *m, uint8_t len)
{
    if (img_mode != IMG_ECO || len < 4u) {
        img_abort();
        return;
    }
    uint8_t  plane = m[1];
    uint16_t total = (uint16_t)m[2] | ((uint16_t)m[3] << 8);
    if (!eco_end_plane(plane, total)) {
        if (eco_wrong_size()) {
            img_failed(SM_IMG_ST_SIZE);
        }
        img_abort();
    }
}

static void img_finish(void)
{
    img_end_due = 0u;
    if (img_mode == IMG_NONE) {
        return;
    }

    struct epd_info info = ganymede_diag.epd;
    bool ok = false;
    uint8_t why = SM_IMG_ST_TIMEOUT;

    if (img_mode == IMG_RAW) {
        if (img_plane != 1u || img_off != BWRY_HALF_BYTES) {
            img_abort();
            return;
        }
        img_mode = IMG_NONE;
        rf_rail_idle();
        ok = epd_stream_end(&info);
        rf_rail_listen();
    } else if (img_mode == IMG_ECO) {
        img_mode = IMG_NONE;
        if (img_told || !eco_has_planes()) {    /* a lost plane: half a picture is none */
            img_failed(SM_IMG_ST_BROKEN);
            return;
        }
        rf_rail_idle();
        why = SM_IMG_ST_NONE;
        if (epd_stream_begin(safe_temp_c(), &info)) {
            why = SM_IMG_ST_TIMEOUT;
            if (eco_decode_bwry()) {
                ok = epd_stream_end(&info);
            } else {
                epd_stream_abort();
                why = SM_IMG_ST_BROKEN;
            }
        }
        rf_rail_listen();
    }

    ganymede_diag.epd = info;
    if (ok) {
        epd_refreshes++;
    }
    img_st = ok ? SM_IMG_ST_DONE : why;
    img_ds = (uint16_t)(info.refresh_ms / 100u);
    want_ext = 1u;
}

/* ── NFC write (4-byte page aligned -> 16-byte NTAG I2C block RMW) ──────── */

static void handle_nfc_write(const uint8_t *m, uint8_t len)
{
    if (len <= SM_NFC_HDR) {
        return;
    }
    uint16_t addr = (uint16_t)m[1] | ((uint16_t)m[2] << 8);
    uint8_t  n    = (uint8_t)(len - SM_NFC_HDR);

    /* Keep writes strictly inside NTAG I2C user blocks 1..0x0B (bytes 0x10..0xBF) */
    if ((addr & 3u) != 0u || (n & 3u) != 0u || addr < 0x10u || (uint32_t)addr + n > 0xC0u) {
        return;
    }

    uint8_t pos = 0u;
    while (pos < n) {
        uint8_t blk = (uint8_t)((addr + pos) >> 4);
        uint8_t boff = (uint8_t)((addr + pos) & 0x0Fu);
        uint8_t take = (uint8_t)(16u - boff);
        if (take > (uint8_t)(n - pos)) {
            take = (uint8_t)(n - pos);
        }

        uint8_t buf[16];
        if (!nfc_read_block(blk, buf)) {
            return;
        }
        for (uint8_t i = 0; i < take; i++) {
            buf[boff + i] = m[SM_NFC_HDR + pos + i];
        }
        if (!nfc_write_block(blk, buf)) {
            return;
        }
        pos = (uint8_t)(pos + take);
    }
}

/* ── SPI flash / NFC dump streaming ─────────────────────────────────────── */

static void dump_step(void)
{
    if (!dump_active || sl_busy()) {
        return;
    }
    uint8_t n = (dump_rem > SM_DUMP_CHUNK) ? SM_DUMP_CHUNK : (uint8_t)dump_rem;
    dump_pkt[0] = SM_OP_FLASH_DATA;
    dump_pkt[1] = (uint8_t)dump_addr;
    dump_pkt[2] = (uint8_t)(dump_addr >> 8);
    dump_pkt[3] = (uint8_t)((dump_addr >> 16) | (dump_is_nfc ? SM_DUMP_NFC : 0u));
    dump_pkt[4] = n;

    if (dump_is_nfc) {
        uint8_t pos = 0u;
        while (pos < n) {
            uint8_t blk = (uint8_t)((dump_addr + pos) >> 4);
            uint8_t boff = (uint8_t)((dump_addr + pos) & 0x0Fu);
            uint8_t take = (uint8_t)(16u - boff);
            if (take > (uint8_t)(n - pos)) {
                take = (uint8_t)(n - pos);
            }
            uint8_t buf[16];
            if (!nfc_read_block(blk, buf)) {
                for (uint8_t i = 0; i < 16u; i++) buf[i] = 0xFFu;
            }
            for (uint8_t i = 0; i < take; i++) {
                dump_pkt[SM_DUMP_HDR + pos + i] = buf[boff + i];
            }
            pos = (uint8_t)(pos + take);
        }
    } else {
        spiflash_open();
        spiflash_read(dump_addr, &dump_pkt[SM_DUMP_HDR], n);
        spiflash_close();
    }

    if (sl_send(SL_NODE_HUB, SL_T_DATA, dump_pkt, (uint8_t)(SM_DUMP_HDR + n)) == SL_OK) {
        dump_addr += n;
        dump_rem   = (uint16_t)(dump_rem - n);
        if (dump_rem == 0u) {
            dump_active = 0u;
        }
        listen_t0 = pm_ms();
    }
}

/* ── ShelfLink callbacks ────────────────────────────────────────────────── */

static void on_rx(const struct sl_rx *rx)
{
    const uint8_t *m = rx->payload;
    if (rx->type != SL_T_DATA || rx->len == 0u) {
        return;
    }

    ganymede_diag.data_rx++;
    listen_t0 = pm_ms();

    switch (m[0]) {
    case SM_OP_IMG_BEGIN:
        img_begin();
        break;
    case SM_OP_IMG_CHUNK:
        img_raw_chunk(m, rx->len);
        break;
    case SM_OP_IMG_ZCHUNK:
        img_eco_chunk(m, rx->len);
        break;
    case SM_OP_IMG_ZEND:
        img_eco_end_plane(m, rx->len);
        break;
    case SM_OP_IMG_END:
        img_end_due = 1u;
        break;
    case SM_OP_FW_BEGIN24:
        (void)fw_rx_begin24(m, rx->len);
        break;
    case SM_OP_FW_CHUNK24:
        (void)fw_rx_chunk24(m, rx->len);
        break;
    case SM_OP_FW_END:
        if (fw_rx_end()) {
            ota_reboot_due = 1u;
            ota_reboot_t0  = pm_ms();
        }
        break;
    case SM_OP_SET_ID:
        if (rx->len >= 3u) {
            uint16_t v = (uint16_t)m[1] | ((uint16_t)m[2] << 8);
            if (v >= 0x0002u && v < 0xFF00u) {
                if (idrec_save(v, poll_s == SHELF_POLL_IDLE_S ? 0u : poll_s)) {
                    node_id = v;
                    ganymede_diag.node_id = node_id;
                    sl_set_local(node_id, SHELF_NET_ID);
                }
            }
        }
        break;
    case SM_OP_SET_POLL:
        if (rx->len >= 3u) {
            uint16_t v = (uint16_t)m[1] | ((uint16_t)m[2] << 8);
            if (v >= SM_POLL_S_MIN) {
                poll_s = v;
                (void)idrec_save(node_id, poll_s);
            }
        }
        break;
    case SM_OP_WIPE:
        rf_rail_idle();
        (void)idrec_erase();
        pm_chip_reset();
        break;
    case SM_OP_FLASH_DUMP:
        if (rx->len >= 6u) {
            uint32_t addr = (uint32_t)m[1] | ((uint32_t)m[2] << 8) | ((uint32_t)(m[3] & 0x7Fu) << 16);
            uint16_t n    = (uint16_t)m[4] | ((uint16_t)m[5] << 8);
            if (n > SM_DUMP_MAX) n = SM_DUMP_MAX;
            if (n > 0u) {
                dump_is_nfc = (m[3] & SM_DUMP_NFC) ? 1u : 0u;
                dump_addr   = addr;
                dump_rem    = n;
                dump_active = 1u;
            }
        }
        break;
    case SM_OP_NFC_WRITE:
        handle_nfc_write(m, rx->len);
        break;
    default:
        break;
    }
}

static void on_done(const struct sl_done *done)
{
    /* Ignore completions of our own FLASH_DATA replies while listening */
    if (phase != PH_WAIT) {
        return;
    }

    const struct sl_rx *rsp = done->rsp;
    last_attempts = done->attempts;
    ganymede_diag.last_attempts = last_attempts;

    if (done->result == SL_OK && rsp && rsp->len >= 2u) {
        fails = 0u;
        want_ext = 0u;
        last_rssi = (int8_t)rsp->rssi;
        ganymede_diag.polls_ok++;
        ganymede_diag.last_rssi = last_rssi;

        if (rsp->payload[SM_RSP_CMD] == SM_CMD_DATA) {
            listen_t0 = pm_ms();
            next_s    = SHELF_POLL_ACTIVE_S;
            phase     = PH_LISTEN;
            ganymede_diag.phase = phase;
            return;
        }
        next_s = poll_s;
        if (rsp->len >= SM_RSP_LEN && rsp->payload[SM_RSP_DELAY]) {
            next_s = (uint16_t)rsp->payload[SM_RSP_DELAY] * 10u;
        }
    } else {
        if (fails < 255u) {
            fails++;
        }
        uint16_t shift = (fails < 5u) ? fails : 5u;
        next_s = (uint16_t)(SHELF_POLL_ACTIVE_S << shift);
        if (next_s > SHELF_POLL_MAX_S) {
            next_s = SHELF_POLL_MAX_S;
        }
    }
    phase = PH_SLEEP;
    ganymede_diag.phase = phase;
}

static void send_poll(void)
{
    uint32_t now = pm_ms();
    uint32_t awake_ms = now - awake_t0;
    active_total_ms += awake_ms;
    uptime_s += awake_ms / 1000u;
    awake_t0 = now;

    uint16_t vdd_mv = hal_vdd_mv();
    uint16_t vdd_q8 = vdd_to_q8(vdd_mv);
    int16_t  tdc    = hal_temp_dc();
    ganymede_diag.vdd_mv  = vdd_mv;
    ganymede_diag.temp_dc = tdc;

    if (vdd_rest_mv > 0u) {
        uint16_t drop = (vdd_rest_mv > vdd_mv) ? (uint16_t)(vdd_rest_mv - vdd_mv) : 0u;
        uint16_t q8   = vdd_to_q8(drop);
        vdd_sag_q8 = (q8 > 254u) ? 254u : (uint8_t)q8;
    }

    if (uptime_s - last_ext_s >= 3600u) {
        want_ext = 1u;
    }

    uint8_t len = SM_POLL_LEN;
    poll_buf[SM_POLL_UPTIME_LO] = (uint8_t)uptime_s;
    poll_buf[SM_POLL_UPTIME_HI] = (uint8_t)(uptime_s >> 8);
    poll_buf[SM_POLL_ATTEMPTS]  = last_attempts;
    poll_buf[SM_POLL_RSSI]      = (uint8_t)last_rssi;
    poll_buf[SM_POLL_VDD_LO]    = (uint8_t)vdd_q8;
    poll_buf[SM_POLL_VDD_HI]    = (uint8_t)(vdd_q8 >> 8);

    if (want_ext) {
        last_ext_s = uptime_s;
        uint32_t tot_s = sleep_total_s + (active_total_ms / 1000u);
        uint16_t avg_ua = 0u;
        uint16_t life_d = 0xFFFFu;
        if (tot_s > 0u) {
            /* EM2 ~2 uA, active/RF ~6 mA (6 uAs/ms), 7.4" BWRY refresh ~500 mAs */
            uint64_t uas = (uint64_t)sleep_total_s * 2ULL
                         + (uint64_t)active_total_ms * 6ULL
                         + (uint64_t)epd_refreshes * 500000ULL;
            uint64_t ua = uas / (uint64_t)tot_s;
            avg_ua = (ua > 65535ULL) ? 65535u : (uint16_t)ua;
            if (avg_ua > 0u) {
                /* 2400 mAh pack (4x CR2450) = 100,000 uA*days */
                uint32_t d = 100000UL / (uint32_t)avg_ua;
                life_d = (d > 65534UL) ? 65534u : (uint16_t)d;
            }
        }
        poll_buf[SM_POLL_FW_MAJOR]    = shelf_fw_info[SHELF_FW_INFO_MAJOR];
        poll_buf[SM_POLL_FW_MINOR]    = shelf_fw_info[SHELF_FW_INFO_MINOR];
        poll_buf[SM_POLL_FW_PATCH]    = shelf_fw_info[SHELF_FW_INFO_PATCH];
        poll_buf[SM_POLL_FW_BUILD_LO] = shelf_fw_info[SHELF_FW_INFO_BLO];
        poll_buf[SM_POLL_FW_BUILD_HI] = shelf_fw_info[SHELF_FW_INFO_BHI];
        poll_buf[SM_POLL_AVG_UA_LO]   = (uint8_t)avg_ua;
        poll_buf[SM_POLL_AVG_UA_HI]   = (uint8_t)(avg_ua >> 8);
        poll_buf[SM_POLL_LIFE_D_LO]   = (uint8_t)life_d;
        poll_buf[SM_POLL_LIFE_D_HI]   = (uint8_t)(life_d >> 8);
        poll_buf[SM_POLL_IMG_ST]      = img_st;
        poll_buf[SM_POLL_IMG_DS_LO]   = (uint8_t)img_ds;
        poll_buf[SM_POLL_IMG_DS_HI]   = (uint8_t)(img_ds >> 8);
        poll_buf[SM_POLL_RADIO]       = 0u;
        poll_buf[SM_POLL_FLAGS]       = 0u;
        poll_buf[SM_POLL_SAG]         = vdd_sag_q8;
        poll_buf[SM_POLL_TEMP]        = (uint8_t)safe_temp_c();
        poll_buf[SM_POLL_EPD_SAG]     = 0xFFu;
        poll_buf[SM_POLL_BOARD]       = SHELF_BOARD_ID;
        len = SM_POLL_EXT5_LEN;
    }

    if (sl_send(SL_NODE_HUB, SL_T_POLL, poll_buf, len) == SL_OK) {
        ganymede_diag.polls_sent++;
        phase = PH_WAIT;
        ganymede_diag.phase = phase;
    }
}

#if SHELF_PORTABLE
/* ── ShelfKit-Portable: images from a phone over Bluetooth ──────────────── */

static struct portable_app bt;

static void bt_message(const uint8_t *m, uint8_t len)
{
    /* Nobody has to pair, so a phone may only change the picture: no firmware, id, wipe,
     * flash or NFC messages. */
    switch (m[0]) {
    case SM_OP_IMG_BEGIN:
        bt.status.phase  = PORTABLE_RECEIVING;
        bt.status.result = 0xFFu;
        img_st = 0xFFu;
        break;
    case SM_OP_IMG_CHUNK:
    case SM_OP_IMG_ZCHUNK:
    case SM_OP_IMG_ZEND:
    case SM_OP_IMG_END:
        break;
    default:
        bt.status.refused++;
        portable_notify();
        return;
    }
    struct sl_rx rx = { .type = SL_T_DATA, .len = len, .payload = m };
    on_rx(&rx);
}

static void bt_work(void)
{
    if (img_end_due) {
        if (img_mode != IMG_NONE) {
            bt.status.phase = PORTABLE_REFRESHING;
            portable_notify();
        }
        img_finish();                           /* ~22 s; the link stays up from the interrupt */
        bt.status.phase      = PORTABLE_IDLE;
        bt.status.result     = (img_st == 0xFFu) ? 0u : img_st;
        bt.status.refresh_ds = img_ds;
        portable_notify();
    } else if (bt.status.phase == PORTABLE_RECEIVING && img_st == 0u) {
        bt.status.phase  = PORTABLE_IDLE;       /* a chunk was out of order or did not fit */
        bt.status.result = 0u;
        portable_notify();
    }
}

static void bt_closed(void)
{
    if (img_mode != IMG_NONE) {
        img_abort();
    }
    img_end_due     = 0u;
    bt.status.phase = PORTABLE_IDLE;
}

static uint32_t bt_sleep_s(uint16_t seconds)
{
    uint32_t active_ms = 0u;
    bt.message = bt_message;
    bt.work    = bt_work;
    bt.closed  = bt_closed;
    bt.node_id = node_id;
    bt.vdd_mv  = hal_vdd_mv();
    bt.temp_c  = safe_temp_c();
    if (img_st == 0xFFu) {
        bt.status.result = 0xFFu;
    }
    uint32_t slept = portable_sleep_s(seconds, &bt, &active_ms);
    active_total_ms += active_ms;
    uptime_s        += active_ms / 1000u;
    return slept;
}
#define pm_sleep_s bt_sleep_s
#endif

int main(void)
{
    ganymede_diag.magic = HW_DIAG_MAGIC;
    ganymede_diag.step  = 1u;

    /* 1. Clocks (38.4 MHz HFXO), GPIO, BURTC 1024 Hz, sensors */
    ganymede_diag.hfxo_ok   = hal_init() ? 1u : 0u;
    ganymede_diag.sysclk_hz = hal_sysclk_hz();
    pm_init();
    delay_ms(5);
    ganymede_diag.temp_dc = hal_temp_dc();
    ganymede_diag.vdd_mv  = hal_vdd_mv();
    vdd_rest_mv           = ganymede_diag.vdd_mv;

    /* 2. External W25Q80 SPI flash & persistent ShelfKit identity record */
    ganymede_diag.step = 2u;
    uint8_t jedec[3] = { 0, 0, 0 };
    spiflash_open();
    spiflash_jedec_id(jedec);
    spiflash_close();
    for (uint8_t i = 0; i < 3u; i++) ganymede_diag.flash_jedec[i] = jedec[i];

    uint16_t stored_id = 0u, stored_poll = 0u;
    if (idrec_load(&stored_id, &stored_poll)) {
        node_id = stored_id;
        if (stored_poll >= SM_POLL_S_MIN) {
            poll_s = stored_poll;
        }
    } else {
        node_id = idrec_default_node();
        (void)idrec_save(node_id, 0u);
    }
    ganymede_diag.node_id = node_id;

    /* 3. NFC NTAG I2C probe */
    ganymede_diag.step = 3u;
    uint8_t nfc0[16];
    if (nfc_read_block(0u, nfc0) && nfc0[0] == 0x04u) {
        ganymede_diag.nfc_ok = 1u;
        for (uint8_t i = 0; i < 7u; i++) ganymede_diag.nfc_uid[i] = nfc0[i];
    }

    /* 4. IEEE 802.15.4 RAIL radio + ShelfLink */
    ganymede_diag.step = 4u;
    uint8_t rerr = sl_init(node_id, SHELF_NET_ID, on_rx, on_done);
    ganymede_diag.radio_err = rerr;

    /* Quick visual boot blink: green = radio + peripherals OK, red = radio init failed */
    led_set(rerr == 0u ? LED_GREEN : LED_RED);
    delay_ms(200);
    led_set(0u);

    /* 5. Service screen (or OTP probe if SHELF_SERVICE_SCREEN == 0) */
    ganymede_diag.step = 5u;
    struct epd_info einfo;
#if SHELF_SERVICE_SCREEN
    rf_rail_idle();
    struct svc_params sp = {
        .node_id = node_id,
        .net_id  = SHELF_NET_ID,
        .channel = RF_RAIL_CHANNEL,
        .vdd_mv  = ganymede_diag.vdd_mv,
        .temp_dc = ganymede_diag.temp_dc,
        .state   = (rerr == 0u) ? "SEARCHING HUB" : "RADIO INIT ERR",
    };
    if (svc_draw(&sp, &einfo)) {
        epd_refreshes++;
    }
    ganymede_diag.epd = einfo;
    if (rerr == 0u) {
        rf_rail_listen();
    }
#else
    (void)epd_probe_otp(&einfo);
    ganymede_diag.epd = einfo;
#endif

    ganymede_diag.step = 6u;
    awake_t0 = pm_ms();
    next_s   = SHELF_FIRST_POLL_S;
    phase    = PH_POLL;
    ganymede_diag.phase = phase;

    for (;;) {
        sl_poll();
        if (ota_reboot_due && (uint32_t)(pm_ms() - ota_reboot_t0) >= 60u) {
            rf_rail_idle();
            pm_chip_reset();
        }
        if (img_end_due) {
            img_finish();
        }
        dump_step();

        switch (phase) {
        case PH_POLL:
            if (ganymede_diag.radio_err == 0u) {
                send_poll();
            } else {
                phase = PH_SLEEP;
            }
            break;

        case PH_LISTEN:
            if ((img_mode != IMG_NONE || fw_rx_active())
                && (uint32_t)(pm_ms() - listen_t0) > 20000u) {
                if (img_mode != IMG_NONE) img_abort();
                if (fw_rx_active())       fw_rx_abort();
            }
            if (img_mode == IMG_NONE && !dump_active && !fw_rx_active() && !ota_reboot_due
                && (uint32_t)(pm_ms() - listen_t0) > SHELF_LISTEN_MS) {
                phase = PH_SLEEP;
                ganymede_diag.phase = phase;
            }
            break;

        case PH_SLEEP:
            if (sl_busy()) {
                break;
            }
            rf_rail_idle();
            {
                uint32_t awake_ms = pm_ms() - awake_t0;
                active_total_ms += awake_ms;
                uptime_s        += awake_ms / 1000u;
                uint32_t slept   = pm_sleep_s(next_s);
                sleep_total_s   += slept;
                uptime_s        += slept;
                awake_t0         = pm_ms();
                /* Measure rested supply voltage before powering up the radio */
                vdd_rest_mv      = hal_vdd_mv();
            }
            if (ganymede_diag.radio_err == 0u) {
                rf_rail_listen();
            }
            phase = PH_POLL;
            ganymede_diag.phase = phase;
            break;

        default: /* PH_WAIT */
            break;
        }
    }
}
