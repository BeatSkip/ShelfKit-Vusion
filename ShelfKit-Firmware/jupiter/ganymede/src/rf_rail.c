/**
 * @file rf_rail.c
 * @brief EFR32FG22 IEEE 802.15.4 radio driver via Silicon Labs RAIL
 *
 * Frame format on air (matches ShelfKit-Firmware/platform/cc25xx/shared/cc_rf/cc2531_rf.c):
 *   PHR (MHR + payload + 2) | 41 88 | seq | PAN lo hi | dst lo hi | src lo hi |
 *   ShelfLink frame | FCS (hardware CRC-16)
 *
 * Promiscuous mode with hardware ACKs disabled; FCF, PAN and destination short address
 * are checked in software so ShelfLink handles all acknowledgements and retries.
 */

#include "rf_rail.h"
#include "rail.h"
#include "rail_ieee802154.h"
#include "hal.h"

#define MHR_LEN     9u
#define FCS_LEN     2u

static RAIL_Handle_t rail_handle = NULL;
static uint8_t tx_fifo[256] __attribute__((aligned(4)));

/* Single-slot RX handoff from RAIL ISR callback to main loop */
static volatile uint8_t rx_ready = 0u;
static uint8_t rx_raw_buf[128];
static uint8_t rx_raw_len = 0u;
static int8_t  rx_raw_rssi = 0;

static volatile uint8_t tx_done = 0u;
static volatile uint8_t tx_failed = 0u;

static uint8_t pkt_payload[RF_RAIL_MAX_DATA];
static struct rf_pkt pkt_out;

static uint16_t my_id  = 0xFFFEu;
static uint8_t  my_net = 0x5Au;
static uint8_t  mac_seq = 0u;

volatile uint32_t rf_rx_raw      = 0u;
volatile uint32_t rf_rx_ok       = 0u;
volatile uint32_t rf_rx_crc_err  = 0u;
volatile uint32_t rf_tx_ok       = 0u;
volatile uint32_t rf_tx_err      = 0u;
volatile uint32_t rf_assert_code = 0u;

void RAILCb_AssertFailed(RAIL_Handle_t handle, uint32_t errorCode)
{
    (void)handle;
    rf_assert_code = errorCode;
}

#if SHELF_PORTABLE
static volatile uint8_t lent = 0u;      /* the Bluetooth driver has the radio */
static bool reconfigure = false;        /* rf_rail_init() again, on the handle we have */
#else
#define reconfigure     false
#endif

static void rail_event_cb(RAIL_Handle_t handle, RAIL_Events_t events)
{
#if SHELF_PORTABLE
    if (lent) {
        ble_radio_event(handle, events);
        return;
    }
#endif
    if (events & RAIL_EVENT_RX_PACKET_RECEIVED) {
        rf_rx_raw++;
        RAIL_RxPacketInfo_t info;
        RAIL_RxPacketHandle_t ph = RAIL_GetRxPacketInfo(handle, RAIL_RX_PACKET_HANDLE_NEWEST, &info);
        if (ph != RAIL_RX_PACKET_HANDLE_INVALID) {
            if (!rx_ready && info.packetBytes >= (1u + MHR_LEN) && info.packetBytes <= sizeof(rx_raw_buf)) {
                RAIL_RxPacketDetails_t details = { 0 };
                RAIL_CopyRxPacket(rx_raw_buf, &info);
                (void)RAIL_GetRxPacketDetails(handle, ph, &details);
                rx_raw_len  = (uint8_t)info.packetBytes;
                rx_raw_rssi = details.rssi;
                rx_ready    = 1u;
            }
            (void)RAIL_ReleaseRxPacket(handle, ph);
        }
    }
    if (events & (RAIL_EVENT_RX_FRAME_ERROR | RAIL_EVENT_RX_FIFO_OVERFLOW)) {
        rf_rx_crc_err++;
    }
    if (events & RAIL_EVENT_TX_PACKET_SENT) {
        rf_tx_ok++;
        tx_done = 1u;
    }
    if (events & (RAIL_EVENT_TX_ABORTED | RAIL_EVENT_TX_BLOCKED |
                  RAIL_EVENT_TX_UNDERFLOW | RAIL_EVENT_TX_CHANNEL_BUSY)) {
        rf_tx_err++;
        tx_failed = 1u;
        tx_done = 1u;
    }
}

static RAIL_Config_t rail_cfg = {
    .eventsCallback = rail_event_cb,
    .protocol       = NULL,
    .scheduler      = NULL,
    .buffer         = { 0 },
};

uint8_t rf_rail_init(void)
{
    if (rail_handle == NULL || reconfigure) {
        if (!reconfigure) {
            rail_handle = RAIL_Init(&rail_cfg, NULL);
        }
        if (rail_handle == NULL) {
            return 1u;
        }

        /* Configure 2.4 GHz HP PA (1.8 V DCDC / rail, as used on RFRTx026D) */
        RAIL_TxPowerConfig_t pcfg = {
            .mode     = RAIL_TX_POWER_MODE_2P4GIG_HP,
            .voltage  = 1800u,
            .rampTime = 10u,
        };
        if (RAIL_ConfigTxPower(rail_handle, &pcfg) != RAIL_STATUS_NO_ERROR) {
            return 2u;
        }
        /* Raw power level ~40 (~+4..+6 dBm on FG22 HP PA; avoids needing huge PA lookup table) */
        (void)RAIL_SetTxPower(rail_handle, 40u);

        RAIL_IEEE802154_Config_t icfg = {
            .addresses = NULL,
            .ackConfig = {
                .enable        = false,
                .ackTimeout    = 1000u,
                .rxTransitions = { .success = RAIL_RF_STATE_RX, .error = RAIL_RF_STATE_RX },
                .txTransitions = { .success = RAIL_RF_STATE_RX, .error = RAIL_RF_STATE_RX },
            },
            .timings = {
                .idleToTx            = 100u,
                .idleToRx            = 100u,
                .rxToTx              = 192u,
                .txToRx              = 192u,
                .rxSearchTimeout     = 0u,
                .txToRxSearchTimeout = 0u,
            },
            .framesMask                         = RAIL_IEEE802154_ACCEPT_STANDARD_FRAMES,
            .promiscuousMode                    = true,
            .isPanCoordinator                   = false,
            .defaultFramePendingInOutgoingAcks  = false,
        };
        if (RAIL_IEEE802154_Init(rail_handle, &icfg) != RAIL_STATUS_NO_ERROR) {
            return 3u;
        }
        if (RAIL_IEEE802154_Config2p4GHzRadio(rail_handle) != RAIL_STATUS_NO_ERROR) {
            return 4u;
        }
        if (RAIL_SetTxFifo(rail_handle, tx_fifo, 0u, sizeof(tx_fifo)) < sizeof(tx_fifo)) {
            return 5u;
        }

        RAIL_Events_t ev = RAIL_EVENT_RX_PACKET_RECEIVED
                         | RAIL_EVENT_RX_FRAME_ERROR
                         | RAIL_EVENT_RX_FIFO_OVERFLOW
                         | RAIL_EVENT_TX_PACKET_SENT
                         | RAIL_EVENT_TX_ABORTED
                         | RAIL_EVENT_TX_BLOCKED
                         | RAIL_EVENT_TX_UNDERFLOW
                         | RAIL_EVENT_TX_CHANNEL_BUSY;
        if (RAIL_ConfigEvents(rail_handle, RAIL_EVENTS_ALL, ev) != RAIL_STATUS_NO_ERROR) {
            return 6u;
        }
    }

    rf_rail_listen();
    return 0u;
}

void rf_rail_set_local(uint16_t node_id, uint8_t net_id)
{
    my_id  = node_id;
    my_net = net_id;
}

void rf_rail_idle(void)
{
#if SHELF_PORTABLE
    if (lent) {
        return;
    }
#endif
    if (rail_handle) {
        RAIL_Idle(rail_handle, RAIL_IDLE_FORCE_SHUTDOWN_CLEAR_FLAGS, true);
    }
}

void rf_rail_listen(void)
{
#if SHELF_PORTABLE
    if (lent) {
        return;
    }
#endif
    if (rail_handle) {
        rx_ready = 0u;
        (void)RAIL_StartRx(rail_handle, RF_RAIL_CHANNEL, NULL);
    }
}

const struct rf_pkt *rf_rail_poll(void)
{
    if (!rx_ready) {
        return NULL;
    }

    uint8_t raw[128];
    uint8_t total = rx_raw_len;
    int8_t  rssi  = rx_raw_rssi;
    for (uint8_t i = 0; i < total; i++) {
        raw[i] = rx_raw_buf[i];
    }
    rx_ready = 0u;

    /* Byte 0 is 802.15.4 PHR (MPDU length including 2-byte FCS).
     * RAIL strips the FCS from packetBytes or includes it depending on options;
     * use PHR - 2 as the authoritative payload+MHR length. */
    uint8_t phr = raw[0] & 0x7Fu;
    if (phr < (MHR_LEN + FCS_LEN)) {
        return NULL;
    }
    uint8_t mpdu_no_fcs = (uint8_t)(phr - FCS_LEN);
    if ((uint8_t)(1u + mpdu_no_fcs) > total) {
        return NULL;
    }
    uint8_t plen = (uint8_t)(mpdu_no_fcs - MHR_LEN);
    if (plen > RF_RAIL_MAX_DATA) {
        return NULL;
    }

    const uint8_t *hdr = &raw[1];
    /* Match cc2531_rf.c: data frame, PAN compression, 16-bit dst & src (FCF 0x8841) */
    if ((hdr[0] & 0x47u) != 0x41u || hdr[1] != 0x88u) {
        return NULL;
    }
    uint16_t pan = (uint16_t)hdr[3] | ((uint16_t)hdr[4] << 8);
    uint16_t dst = (uint16_t)hdr[5] | ((uint16_t)hdr[6] << 8);
    uint16_t src = (uint16_t)hdr[7] | ((uint16_t)hdr[8] << 8);
    if (pan != (uint16_t)(RF_RAIL_PAN_BASE | my_net) || dst != my_id) {
        return NULL;
    }

    for (uint8_t i = 0; i < plen; i++) {
        pkt_payload[i] = raw[1u + MHR_LEN + i];
    }
    rf_rx_ok++;

    pkt_out.dst  = dst;
    pkt_out.src  = src;
    pkt_out.net  = my_net;
    pkt_out.len  = plen;
    pkt_out.rssi = rssi;
    pkt_out.data = pkt_payload;
    return &pkt_out;
}

uint8_t rf_rail_send(uint16_t dst, uint8_t net, const uint8_t *data, uint8_t len)
{
    if (!rail_handle || len > RF_RAIL_MAX_DATA) {
        return 1u;
    }

    uint8_t frame[1u + MHR_LEN + RF_RAIL_MAX_DATA];
    uint16_t pan = (uint16_t)(RF_RAIL_PAN_BASE | net);

    frame[0] = (uint8_t)(MHR_LEN + len + FCS_LEN);   /* PHR: MPDU incl. 2-byte FCS */
    frame[1] = 0x41u;                                 /* FCF lo: data + PAN compression */
    frame[2] = 0x88u;                                 /* FCF hi: 16-bit dst + src */
    frame[3] = mac_seq++;
    frame[4] = (uint8_t)pan;
    frame[5] = (uint8_t)(pan >> 8);
    frame[6] = (uint8_t)dst;
    frame[7] = (uint8_t)(dst >> 8);
    frame[8] = (uint8_t)my_id;
    frame[9] = (uint8_t)(my_id >> 8);
    for (uint8_t i = 0; i < len; i++) {
        frame[1u + MHR_LEN + i] = data[i];
    }

    tx_done = 0u;
    tx_failed = 0u;
    RAIL_ResetFifo(rail_handle, true, false);
    uint16_t flen = (uint16_t)(1u + MHR_LEN + len);
    if (RAIL_WriteTxFifo(rail_handle, frame, flen, true) != flen) {
        return 2u;
    }
    if (RAIL_StartTx(rail_handle, RF_RAIL_CHANNEL, RAIL_TX_OPTIONS_DEFAULT, NULL) != RAIL_STATUS_NO_ERROR) {
        return 3u;
    }

    /* Wait up to 15 ms for TX completion (~2 ms air time) */
    for (uint16_t ms = 0; ms < 15u && !tx_done; ms++) {
        delay_ms(1);
    }
    if (!tx_done || tx_failed) {
        rf_rail_listen();
        return 4u;
    }
    return 0u;
}

#if SHELF_PORTABLE
RAIL_Handle_t rf_rail_borrow(void)
{
    if (rail_handle != NULL) {
        rf_rail_idle();
        (void)RAIL_IEEE802154_Deinit(rail_handle);
        lent = 1u;
    }
    return rail_handle;
}

uint8_t rf_rail_give_back(void)
{
    uint8_t err = 0u;
    lent = 0u;
    if (rail_handle != NULL) {
        reconfigure = true;
        err = rf_rail_init();
        reconfigure = false;
        rf_rail_idle();
    }
    return err;
}

uint8_t rf_rail_power(void)
{
    RAIL_TxPowerConfig_t pcfg = {
        .mode     = RAIL_TX_POWER_MODE_2P4GIG_HP,
        .voltage  = 1800u,
        .rampTime = 10u,
    };
    if (RAIL_ConfigTxPower(rail_handle, &pcfg) != RAIL_STATUS_NO_ERROR) {
        return 2u;
    }
    (void)RAIL_SetTxPower(rail_handle, 40u);
    return 0u;
}
#endif
