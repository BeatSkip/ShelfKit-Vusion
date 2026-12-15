/**
 * @file cc2531_rf.c
 * @brief CC2530/CC2531 IEEE 802.15.4 radio behind the cc_rf.h API
 *
 * Frame on air (see cc_rf.h): PHR | 41 88 | seq | PAN lo hi | dst lo hi | src lo hi |
 * ShelfLink frame | FCS. The radio's own frame filter is off (it would also want ACK
 * handling); cc_rf_poll checks frame type, PAN and destination in software.
 *
 * Register values from the CC253x User's Guide (SWRU191), section "Register settings
 * update": TXFILTCFG 0x09, AGCCTRL1 0x15, FSCAL1 0x00 replace poor reset values.
 * With AUTOCRC (FRMCTRL0 bit 6, reset value) the two FCS bytes in the RX FIFO are
 * replaced by RSSI (signed, dBm + 73) and CRC_OK (bit 7) | correlation (bits 6:0).
 */

#include "cc_hal.h"
#include "cc_rf.h"

#define ISRXON      0xE3
#define ISTXON      0xE9
#define ISRFOFF     0xEF
#define ISFLUSHRX   0xED
#define ISFLUSHTX   0xEE

#define FSM_FIFO    0x80        /* FSMSTAT1: RX FIFO holds data */
#define FSM_FIFOP   0x40        /* FSMSTAT1: a whole frame (FIFOPCTRL = 127) */
#define IRQF1_TXDONE 0x02

#define RSSI_OFFSET 73
#define MHR_LEN     9           /* FCF 2, seq 1, PAN 2, dst 2, src 2 */
#define FCS_LEN     2
#define FRAME_MAX   127

static uint8_t __xdata pkt_buf[CC_RF_MAX_DATA];
static struct cc_rf_pkt __xdata pkt;
static uint16_t __xdata my_id;
static uint8_t __xdata my_net;
static uint8_t __xdata seq;

uint16_t __xdata cc_rf_crc_err;
uint16_t __xdata cc_rf_overflows;

static void flush_rx(void)
{
    RFST = ISFLUSHRX;
    RFST = ISFLUSHRX;           /* twice, per the User's Guide */
}

static void rx_on(void)
{
    flush_rx();
    RFST = ISRXON;
}

uint8_t cc_rf_init(void)
{
    uint8_t id = CHIPID;

    if (id != 0xB5 && id != 0xA5)       /* CC2531, CC2530 */
        return 1;

    RFST = ISRFOFF;
    TXFILTCFG = 0x09;
    AGCCTRL1 = 0x15;
    FSCAL1 = 0x00;

    FRMFILT0 = 0x0C;                    /* frame filtering off, max frame version kept */
    SRCMATCH = 0x00;                    /* no source matching, no auto pending bits */
    FRMCTRL0 = 0x40;                    /* AUTOCRC, no AUTOACK, RSSI + CRC_OK/corr appended */
    FRMCTRL1 = 0x01;                    /* SET_RXENMASK_ON_TX: back to RX after TX */
    FIFOPCTRL = FRAME_MAX;              /* FIFOP only for a complete frame */
    FREQCTRL = (uint8_t)(11 + 5 * (CC_RF_CHANNEL - 11));
    TXPOWER = CC_RF_PA;

    RFIRQF0 = 0;
    RFIRQF1 = 0;
    rx_on();
    return 0;
}

void cc_rf_set_local(uint16_t node_id, uint8_t net_id)
{
    my_id = node_id;
    my_net = net_id;
}

const struct cc_rf_pkt __xdata *cc_rf_poll(void)
{
    uint8_t st = FSMSTAT1;
    uint8_t n, i, b, ok, rssi;
    uint8_t hdr[MHR_LEN];
    uint16_t pan, dst;

    if (!(st & FSM_FIFOP))
        return 0;
    if (!(st & FSM_FIFO)) {             /* FIFOP without FIFO: RX FIFO overflow */
        cc_rf_overflows++;
        rx_on();
        return 0;
    }

    n = RFD & 0x7F;                     /* PHR: MPDU length including the FCS */
    if (n < FCS_LEN || n > RXFIFOCNT) { /* malformed or not all there: start over */
        rx_on();
        return 0;
    }
    n -= FCS_LEN;

    if (n < MHR_LEN || n - MHR_LEN > CC_RF_MAX_DATA) {
        for (i = 0; i < n + FCS_LEN; i++)
            (void)RFD;                  /* not ours: drop it, keep any frame behind it */
        return 0;
    }
    for (i = 0; i < MHR_LEN; i++)
        hdr[i] = RFD;
    n -= MHR_LEN;
    for (i = 0; i < n; i++)
        pkt_buf[i] = RFD;
    rssi = RFD;
    ok = RFD;

    if (!(ok & 0x80)) {
        cc_rf_crc_err++;
        return 0;
    }
    /* data frame, PAN id compression, short dst and src addresses */
    if ((hdr[0] & 0x47) != 0x41 || hdr[1] != 0x88)
        return 0;
    pan = (uint16_t)hdr[3] | ((uint16_t)hdr[4] << 8);
    dst = (uint16_t)hdr[5] | ((uint16_t)hdr[6] << 8);
    if (pan != (CC_RF_PAN_BASE | my_net) || dst != my_id)
        return 0;

    {
        int16_t dbm = (int16_t)(int8_t)rssi - RSSI_OFFSET;
        pkt.rssi = (int8_t)(dbm < -128 ? -128 : dbm);
    }
    b = ok & 0x7F;                      /* correlation, ~50 (worst) .. ~110 (best) */
    pkt.lqi = b;
    pkt.dst = dst;
    pkt.net = my_net;
    pkt.len = n;
    pkt.data = pkt_buf;
    return &pkt;
}

uint8_t cc_rf_send(uint16_t dst, uint8_t net, const uint8_t __xdata *data, uint8_t len)
{
    uint16_t pan = CC_RF_PAN_BASE | net;
    uint16_t t0;
    uint8_t i, err = 0;

    if (len > CC_RF_MAX_DATA)
        return 1;

    RFST = ISFLUSHTX;
    RFD = (uint8_t)(MHR_LEN + len + FCS_LEN);
    RFD = 0x41;
    RFD = 0x88;
    RFD = seq++;
    RFD = (uint8_t)pan;
    RFD = (uint8_t)(pan >> 8);
    RFD = (uint8_t)dst;
    RFD = (uint8_t)(dst >> 8);
    RFD = (uint8_t)my_id;
    RFD = (uint8_t)(my_id >> 8);
    for (i = 0; i < len; i++)
        RFD = data[i];

    RFIRQF1 = (uint8_t)~IRQF1_TXDONE;   /* R/W0 flags: write, do not read-modify-write */
    RFST = ISTXON;
    t0 = cc_ms();
    while (!(RFIRQF1 & IRQF1_TXDONE)) {
        if ((uint16_t)(cc_ms() - t0) > 10) {   /* 48 bytes take ~1.7 ms + 192 us turnaround */
            err = 1;
            break;
        }
    }
    RFIRQF1 = (uint8_t)~IRQF1_TXDONE;
    RFST = ISRXON;                      /* back to RX in any case (a timeout too) */
    return err;
}
