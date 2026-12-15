/**
 * @file cc2500.c
 * @brief CC2500 as the 2.4 GHz radio of the CC2510 fleet (SES-imagotag G1)
 *
 * The CC2510 is a CC2500 radio core with an 8051 around it, so the register values are
 * the ones platform/cc25xx/shared/cc_rf/cc_rf.c writes: 26 MHz crystal, 2400 MHz + CHANNR x 199.95 kHz,
 * 250 kBaud MSK, 4 preamble bytes, sync D3 91 sent twice (30/32), whitening, CRC-16,
 * variable length, two status bytes appended. Keep both files in step.
 *
 * Differences from the CC2510 version:
 *   - a 64-byte FIFO instead of DMA through RFD; a frame is at most 1 + 40 + 2 bytes;
 *   - MCSM0 PO_TIMEOUT = 2 (the external crystal module needs the longer start-up);
 *   - RSSI offset 72 dB at 250 kBaud (SWRS040, table "RSSI offset");
 *   - no automatic calibration (MCSM0 FS_AUTOCAL = 0): going back to RX after a packet or a
 *     transmission takes ~0.1 ms instead of ~0.9 ms. The synthesizer is calibrated at start
 *     and every CAL_EVERY_MS while nothing is being received.
 * RXOFF_MODE and TXOFF_MODE are IDLE, as on the CC2510: the radio stops after every packet,
 * and cc2500_poll re-arms it, so a packet never lands on top of an unread one.
 */

#include <string.h>
#include "ccx.h"
#include "hub_config.h"
#include "pico/time.h"
#include "radio.h"

#define PARTNUM_CC2500  0x80
#define RSSI_OFFSET     72
#define PKT_MAX         (RADIO_ADDR_LEN + RADIO_MAX_DATA)      /* PKTLEN */
#define CAL_EVERY_MS    (5u * 60u * 1000u)
#define RESTART_GUARD_US 1000   /* IDLE this soon after SRX is the radio still starting */

static const ccx_t bus = {
    .spi = CC2500_SPI, .sck = CC2500_SCK, .mosi = CC2500_MOSI, .miso = CC2500_MISO, .cs = CC2500_CS,
};

static const uint8_t regs[][2] = {
    { CCX_IOCFG2,   CC2500_IOCFG2 },
    { CCX_IOCFG0,   CC2500_IOCFG0 },
    { CCX_FIFOTHR,  0x07 },
    { CCX_SYNC1,    0xD3 },
    { CCX_SYNC0,    0x91 },
    { CCX_PKTLEN,   PKT_MAX },
    { CCX_PKTCTRL1, 0x04 },     /* APPEND_STATUS, no address check, PQT 0 */
    { CCX_PKTCTRL0, 0x45 },     /* whitening, CRC on, variable length */
    { CCX_ADDR,     0x00 },
    { CCX_CHANNR,   CC2500_CHANNEL },
    { CCX_FSCTRL1,  0x0A },     /* IF 254 kHz - check */
    { CCX_FSCTRL0,  0x00 },
    { CCX_FREQ2,    0x5C },     /* 2400.000 MHz: 0x5C4EC4 x 26 MHz / 2^16 */
    { CCX_FREQ1,    0x4E },
    { CCX_FREQ0,    0xC4 },
    { CCX_MDMCFG4,  0x2D },     /* RX bandwidth 541 kHz, DRATE_E 13 */
    { CCX_MDMCFG3,  0x3B },     /* DRATE_M 59: 249.94 kBaud */
    { CCX_MDMCFG2,  0x73 },     /* MSK, 30/32 sync bits */
    { CCX_MDMCFG1,  0x22 },     /* 4 preamble bytes, CHANSPC_E 2 */
    { CCX_MDMCFG0,  0xF8 },     /* CHANSPC_M 248: 199.95 kHz */
    { CCX_DEVIATN,  0x00 },
    { CCX_MCSM2,    0x07 },
    { CCX_MCSM1,    0x00 },     /* CCA always clear, RXOFF -> IDLE, TXOFF -> IDLE */
    { CCX_MCSM0,    0x08 },     /* FS_AUTOCAL never (see calibrate()), PO_TIMEOUT 149-155 us */
    { CCX_FOCCFG,   0x1D },
    { CCX_BSCFG,    0x1C },
    { CCX_AGCCTRL2, 0xC7 },
    { CCX_AGCCTRL1, 0x00 },
    { CCX_AGCCTRL0, 0xB0 },
    { CCX_FREND1,   0xB6 },
    { CCX_FREND0,   0x10 },
    { CCX_FSCAL3,   0xEA },
    { CCX_FSCAL2,   0x0A },
    { CCX_FSCAL1,   0x00 },
    { CCX_FSCAL0,   0x11 },
    { CCX_TEST2,    0x88 },
    { CCX_TEST1,    0x31 },
    { CCX_TEST0,    0x0B },     /* SWRS040: 0x0B (the CC2510's TEST0 0x09 is its own) - check */
};

static uint8_t rx_buf[1 + PKT_MAX + 2];
static struct radio_pkt pkt;
static absolute_time_t armed_at, cal_at;

static void rx_arm(void)
{
    ccx_idle(&bus);
    ccx_strobe(&bus, CCX_SFRX);
    ccx_strobe(&bus, CCX_SRX);
    armed_at = get_absolute_time();
}

static bool init(struct radio *r)
{
    uint8_t part, ver;

    (void)r;
    ccx_bus_init(&bus, CCX_SPI_HZ);
    if (!ccx_reset(&bus))
        return false;
    part = ccx_status(&bus, CCX_PARTNUM);
    ver = ccx_status(&bus, CCX_VERSION);
    if (part != PARTNUM_CC2500 || ver == 0x00 || ver == 0xFF)
        return false;
    ccx_write_table(&bus, regs, sizeof(regs) / sizeof(regs[0]));
    ccx_write(&bus, CCX_PATABLE, CC2500_PA);
    ccx_calibrate(&bus);
    cal_at = get_absolute_time();
    rx_arm();
    return true;
}

static const struct radio_pkt *poll(struct radio *r, uint16_t node, uint8_t net)
{
    uint8_t st = ccx_status(&bus, CCX_MARCSTATE) & 0x1F;
    uint8_t n, len, status;

    if (st == CCX_MS_RXOVF || st == CCX_MS_TXUNF) {
        r->overflows++;
        ccx_strobe(&bus, CCX_SFTX);
        rx_arm();
        return NULL;
    }
    if (st == CCX_MS_RX) {
        /* recalibrate now and then, only while no packet is coming in (~0.8 ms deaf) */
        if (absolute_time_diff_us(cal_at, get_absolute_time()) > (int64_t)CAL_EVERY_MS * 1000 &&
            (ccx_status(&bus, CCX_RXBYTES) & 0x7F) == 0) {
            ccx_calibrate(&bus);
            cal_at = get_absolute_time();
            rx_arm();
        }
        return NULL;
    }
    if (st != CCX_MS_IDLE)
        return NULL;                    /* between states */

    /* IDLE: a packet has ended (RXOFF_MODE), or something stopped the receiver */
    n = ccx_status(&bus, CCX_RXBYTES) & 0x7F;
    if (n == 0) {
        /* SRX may still read IDLE for a moment: re-arm only a receiver that stays idle */
        if (absolute_time_diff_us(armed_at, get_absolute_time()) > RESTART_GUARD_US)
            rx_arm();
        return NULL;
    }
    len = ccx_read(&bus, CCX_FIFO);
    if (len > PKT_MAX || (unsigned)len + 3 > n) {
        r->overflows++;
        rx_arm();
        return NULL;
    }
    rx_buf[0] = len;
    ccx_read_burst(&bus, CCX_FIFO, &rx_buf[1], (unsigned)len + 2);
    rx_arm();                           /* listen again before the caller gets busy */

    status = rx_buf[len + 2];           /* CRC_OK | LQI */
    if (!(status & 0x80)) {
        r->crc_err++;
        return NULL;
    }
    if (len < RADIO_ADDR_LEN)
        return NULL;
    pkt.dst = (uint16_t)(rx_buf[1] | (rx_buf[2] << 8));
    pkt.net = rx_buf[3];
    if (pkt.net != net || pkt.dst != node)
        return NULL;
    {
        int dbm = (int8_t)rx_buf[len + 1] / 2 - RSSI_OFFSET;
        pkt.rssi = (int8_t)(dbm < -128 ? -128 : dbm);
    }
    pkt.lqi = status & 0x7F;
    pkt.len = (uint8_t)(len - RADIO_ADDR_LEN);
    pkt.data = &rx_buf[1 + RADIO_ADDR_LEN];
    return &pkt;
}

static bool send(struct radio *r, uint16_t dst, uint8_t net, const uint8_t *data, uint8_t len)
{
    uint8_t buf[1 + PKT_MAX];
    absolute_time_t until;
    bool ok = false;

    (void)r;
    if (len > RADIO_MAX_DATA)
        return false;
    buf[0] = (uint8_t)(RADIO_ADDR_LEN + len);
    buf[1] = (uint8_t)dst;
    buf[2] = (uint8_t)(dst >> 8);
    buf[3] = net;
    memcpy(&buf[4], data, len);

    ccx_idle(&bus);
    ccx_strobe(&bus, CCX_SFTX);
    ccx_write_burst(&bus, CCX_FIFO, buf, (unsigned)len + 4);
    ccx_strobe(&bus, CCX_STX);
    /* a full frame is ~1.6 ms on air plus ~0.8 ms calibration */
    until = make_timeout_time_ms(10);
    while (!time_reached(until)) {
        if ((ccx_status(&bus, CCX_TXBYTES) & 0x7F) == 0 &&
            (ccx_status(&bus, CCX_MARCSTATE) & 0x1F) == CCX_MS_IDLE) {
            ok = true;
            break;
        }
    }
    rx_arm();
    return ok;
}

void cc2500_radio(struct radio *r)
{
    memset(r, 0, sizeof(*r));
    r->name = "cc2500";
    r->channel = CC2500_CHANNEL;
    r->init = init;
    r->poll = poll;
    r->send = send;
}
