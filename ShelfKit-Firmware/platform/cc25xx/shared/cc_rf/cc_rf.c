/**
 * @file cc_rf.c
 * @brief CC2510 radio driver, see cc_rf.h
 *
 * Register values: the 250 kBaud MSK settings SmartRF Studio gives the CC2500/CC2510 family
 * for a 26 MHz crystal, with the frequency moved to 2400 MHz + channel spacing and the
 * packet engine set for variable length, whitening, CRC and two appended status bytes.
 * Anything marked "check" is worth confirming against SmartRF Studio on the real board.
 *
 * The CC2510 has no RX/TX FIFO: every byte passes through RFD, so the radio is fed by DMA
 * (trigger 19 = RADIO). Channel 0 receives (VLEN = n+3: length byte, n bytes, RSSI, LQI/CRC),
 * channel 1 transmits (VLEN = n+1). RXOFF_MODE and TXOFF_MODE are IDLE, so the radio stops
 * after every packet and this driver re-arms the receiver itself - no packet can run into a
 * DMA channel that is not ready for it.
 */

#include <cc2510fx.h>
#include "cc_hal.h"
#include "cc_rf.h"

/* TEST2..TEST0 are missing from SDCC's cc2510fx.h (it follows the preliminary datasheet) */
SFRX(CC_TEST2, 0xDF23);
SFRX(CC_TEST1, 0xDF24);
SFRX(CC_TEST0, 0xDF25);

#define RFST_SRX        0x02
#define RFST_STX        0x03
#define RFST_SIDLE      0x04

#define MARC_IDLE       0x01
#define MARC_RX_OVF     0x11
#define MARC_TX_UNF     0x16

#define RFIF_DONE       0x10

#define X_RFD_ADDR      0xDFD9u
#define DMA_TRIG_RADIO  19

#define PKT_MAX         (CC_RF_ADDR_LEN + CC_RF_MAX_DATA)       /* PKTLEN */
#define BUF_LEN         (1 + PKT_MAX + 2)

#define RSSI_OFFSET     71      /* dB, CC2510 at 250 kBaud (SWRS055, "RSSI offset") - check */

struct dma_desc {
    uint8_t src_h, src_l, dst_h, dst_l;
    uint8_t vlen_len_h;         /* VLEN[7:5] | LEN[12:8] */
    uint8_t len_l;
    uint8_t ctl1;               /* WORDSIZE[7] TMODE[6:5] TRIG[4:0] */
    uint8_t ctl2;               /* SRCINC[7:6] DESTINC[5:4] IRQMASK[3] M8[2] PRIORITY[1:0] */
};

static struct dma_desc __xdata dma[2];       /* [0] = channel 0 (RX), [1] = channel 1 (TX) */
static uint8_t __xdata rx_buf[BUF_LEN + 2];   /* +2: VLEN n+3 may run 2 past LEN if n > PKTLEN */
static uint8_t __xdata tx_buf[BUF_LEN];
static uint8_t __xdata pkt_buf[PKT_MAX];
static struct cc_rf_pkt __xdata pkt;
static uint16_t __xdata my_id;
static uint8_t __xdata my_net;
static uint16_t __xdata stall_t0;
static uint8_t __xdata stalled;

uint16_t __xdata cc_rf_crc_err;
uint16_t __xdata cc_rf_overflows;

static void dma_settle(void)
{
    /* a channel is armed 9 system clocks after DMAARM is written (SWRS055, DMA section) */
    __asm
        nop
        nop
        nop
        nop
        nop
        nop
        nop
        nop
        nop
        nop
    __endasm;
}

static void rx_arm(void);

static void go_idle(void)
{
    uint16_t t0 = cc_ms();

    RFST = RFST_SIDLE;
    while (MARCSTATE != MARC_IDLE && (uint16_t)(cc_ms() - t0) < 5)
        ;
}

void cc_rf_idle(void)
{
    go_idle();
    DMAARM = 0x81;                      /* nothing armed while the radio is off */
}

void cc_rf_listen(void)
{
    rx_arm();
}

static void rx_arm(void)
{
    go_idle();
    DMAARM = 0x81;                      /* abort channel 0 if it was still armed */
    DMAIRQ = (uint8_t)~0x01;            /* R/W0 flags: write 0 to this one only */
    DMAARM = 0x01;
    dma_settle();
    RFIF = (uint8_t)~RFIF_DONE;
    RFST = RFST_SRX;
    stalled = 0;
}

uint8_t cc_rf_init(void)
{
    uint8_t part = PARTNUM;

    /* Packet engine */
    SYNC1 = 0xD3;
    SYNC0 = 0x91;
    PKTLEN = PKT_MAX;
    PKTCTRL1 = 0x04;                    /* APPEND_STATUS, no address check, PQT 0 */
    PKTCTRL0 = 0x45;                    /* whitening, CRC on, variable length */
    ADDR = 0x00;
    CHANNR = CC_RF_CHANNEL;

    /* 26 MHz crystal, 250 kBaud MSK (SmartRF Studio CC2500/CC2510 preset) */
    FSCTRL1 = 0x0A;                     /* IF 254 kHz - check */
    FSCTRL0 = 0x00;
    FREQ2 = 0x5C;                       /* 2400.000 MHz: 0x5C4EC4 x 26 MHz / 2^16 */
    FREQ1 = 0x4E;
    FREQ0 = 0xC4;
    MDMCFG4 = 0x2D;                     /* RX bandwidth 541 kHz, DRATE_E 13 */
    MDMCFG3 = 0x3B;                     /* DRATE_M 59: 249.94 kBaud */
    MDMCFG2 = 0x73;                     /* MSK, 30/32 sync bits */
    MDMCFG1 = 0x22;                     /* 4 preamble bytes, CHANSPC_E 2 */
    MDMCFG0 = 0xF8;                     /* CHANSPC_M 248: 199.95 kHz */
    DEVIATN = 0x00;
    MCSM2 = 0x07;
    MCSM1 = 0x00;                       /* CCA_MODE 00 (always clear), RXOFF -> IDLE, TXOFF -> IDLE */
    MCSM0 = 0x14;                       /* FS_AUTOCAL from IDLE to RX/TX */
    FOCCFG = 0x1D;
    BSCFG = 0x1C;
    AGCCTRL2 = 0xC7;
    AGCCTRL1 = 0x00;
    AGCCTRL0 = 0xB0;
    FREND1 = 0xB6;
    FREND0 = 0x10;
    FSCAL3 = 0xEA;
    FSCAL2 = 0x0A;
    FSCAL1 = 0x00;
    FSCAL0 = 0x11;
    CC_TEST2 = 0x88;
    CC_TEST1 = 0x31;
    CC_TEST0 = 0x09;
    PA_TABLE0 = CC_RF_PA;

    /* DMA channel 0: RFD -> rx_buf, length from the first byte + 3 */
    dma[0].src_h = (uint8_t)(X_RFD_ADDR >> 8);
    dma[0].src_l = (uint8_t)X_RFD_ADDR;
    dma[0].dst_h = (uint8_t)((uint16_t)rx_buf >> 8);
    dma[0].dst_l = (uint8_t)(uint16_t)rx_buf;
    dma[0].vlen_len_h = 0x80;               /* VLEN = 100: n + 3, LEN[12:8] = 0 */
    dma[0].len_l = (uint8_t)BUF_LEN;
    dma[0].ctl1 = DMA_TRIG_RADIO;                              /* byte, single, RADIO */
    dma[0].ctl2 = 0x1A;                 /* dest += 1, IRQMASK, priority high */

    /* DMA channel 1: tx_buf -> RFD, length from the first byte + 1 */
    dma[1].src_h = (uint8_t)((uint16_t)tx_buf >> 8);
    dma[1].src_l = (uint8_t)(uint16_t)tx_buf;
    dma[1].dst_h = (uint8_t)(X_RFD_ADDR >> 8);
    dma[1].dst_l = (uint8_t)X_RFD_ADDR;
    dma[1].vlen_len_h = 0x20;               /* VLEN = 001: n + 1, LEN[12:8] = 0 */
    dma[1].len_l = (uint8_t)BUF_LEN;
    dma[1].ctl1 = DMA_TRIG_RADIO;
    dma[1].ctl2 = 0x4A;                 /* src += 1, IRQMASK, priority high */

    DMA0CFGH = (uint8_t)((uint16_t)&dma[0] >> 8);
    DMA0CFGL = (uint8_t)(uint16_t)&dma[0];
    DMA1CFGH = (uint8_t)((uint16_t)&dma[1] >> 8);
    DMA1CFGL = (uint8_t)(uint16_t)&dma[1];

    rx_arm();

    /* seed the random generator with radio noise (RNDL written twice seeds it) */
    cc_delay_ms(2);
    RNDL = RSSI;
    RNDL = (uint8_t)(RSSI ^ (uint8_t)cc_ms());

    return (part == 0x81 || part == 0x91) ? 0 : 1;      /* CC2510 / CC2511 */
}

void cc_rf_set_local(uint16_t node_id, uint8_t net_id)
{
    my_id = node_id;
    my_net = net_id;
}

const struct cc_rf_pkt __xdata *cc_rf_poll(void)
{
    uint8_t n, i, st;

    if (!(DMAIRQ & 0x01)) {
        /* No packet. Watch for a receiver that stopped without one (overflow, or an
         * IDLE that outlived the hand-over from the radio to the DMA by far). */
        st = MARCSTATE;
        if (st == MARC_RX_OVF || st == MARC_IDLE) {
            if (!stalled) {
                stalled = 1;
                stall_t0 = cc_ms();
            } else if ((uint16_t)(cc_ms() - stall_t0) > 3) {
                if (st == MARC_RX_OVF)
                    cc_rf_overflows++;
                rx_arm();
            }
        } else {
            stalled = 0;
        }
        return 0;
    }

    n = rx_buf[0];
    if (n > PKT_MAX) {                  /* cannot happen with PKTLEN set; be safe */
        rx_arm();
        return 0;
    }
    st = rx_buf[n + 2];                 /* CRC_OK | LQI */
    {
        int16_t dbm = (int16_t)((int8_t)rx_buf[n + 1]) / 2 - RSSI_OFFSET;
        pkt.rssi = (int8_t)(dbm < -128 ? -128 : dbm);
    }
    pkt.lqi = (uint8_t)(st & 0x7F);
    for (i = 0; i < n; i++)
        pkt_buf[i] = rx_buf[1 + i];
    rx_arm();                           /* listen again before the caller gets busy */

    if (!(st & 0x80)) {
        cc_rf_crc_err++;
        return 0;
    }
    if (n < CC_RF_ADDR_LEN)
        return 0;
    pkt.dst = (uint16_t)pkt_buf[0] | ((uint16_t)pkt_buf[1] << 8);
    pkt.net = pkt_buf[2];
    if (pkt.net != my_net || pkt.dst != my_id)
        return 0;
    pkt.len = (uint8_t)(n - CC_RF_ADDR_LEN);
    pkt.data = &pkt_buf[CC_RF_ADDR_LEN];
    return &pkt;
}

uint8_t cc_rf_send(uint16_t dst, uint8_t net, const uint8_t __xdata *data, uint8_t len)
{
    uint8_t i, err = 0;
    uint16_t t0;

    if (len > CC_RF_MAX_DATA)
        return 1;
    go_idle();
    DMAARM = 0x81;                      /* the receiver's channel must not see TX bytes */
    tx_buf[0] = (uint8_t)(CC_RF_ADDR_LEN + len);
    tx_buf[1] = (uint8_t)dst;
    tx_buf[2] = (uint8_t)(dst >> 8);
    tx_buf[3] = net;
    for (i = 0; i < len; i++)
        tx_buf[4 + i] = data[i];

    DMAIRQ = (uint8_t)~0x02;
    DMAARM = 0x02;
    dma_settle();
    RFIF = (uint8_t)~RFIF_DONE;
    RFST = RFST_STX;
    t0 = cc_ms();
    while (!(RFIF & RFIF_DONE)) {
        if ((uint16_t)(cc_ms() - t0) > 10) {   /* a full frame is ~1.6 ms + calibration */
            err = 1;
            break;
        }
    }
    DMAARM = 0x82;                      /* abort TX channel (no-op when it finished) */
    rx_arm();
    return err;
}
