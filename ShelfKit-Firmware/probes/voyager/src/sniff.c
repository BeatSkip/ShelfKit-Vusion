/**
 * @file sniff.c
 * @brief CC1101 receive-only sniffer for the Axsem (AX5043) fleet, on USB port 1
 *
 * Step 2 of the hub plan: prove the CC1101 can hear what the AX5043 sends before it is
 * trusted to answer tags. Nothing is transmitted.
 *
 * What the AX5043 sends (platform/ax8052/shared/axradio/config.c): 100 kbit/s 2-FSK, 25 kHz deviation,
 * 26 MHz crystal, a preamble of HDLC flags (0x7E), the 32-bit sync word CC AA CC AA, then
 * FRAMING 0x24 = HDLC (bit stuffing) with CRC-16, ENCODING 0 (no NRZI, no scrambler),
 * bytes LSB first: [len][dst lo][dst hi][net][ShelfLink frame][CRC-16].
 * Profiles 0/1/2/5/6 add the AX5043's rate-1/2 convolutional FEC, which the CC1101 cannot
 * undo; only the uncoded profiles 3 and 4 can decode here.
 *
 * The CC1101 has no HDLC and sends MSB first, so it only finds the sync word; this file does
 * the rest in software: skip opening flags, cut at the closing flag, remove stuffed zeros,
 * assemble bytes LSB first, check the CRC both ways (with and without the final inversion)
 * and decode the ShelfLink header.
 *
 * Capture with as little deaf time as possible (a hub reply can follow a tag frame within a
 * millisecond):
 *   - infinite packet length: the bytes after the sync word are streamed out of the 64-byte
 *     FIFO while they arrive (one byte is always left in it while the packet runs, as
 *     SWRS061 asks), and the capture ends at the closing HDLC flag, whatever the length
 *     (up to RAW_MAX bytes);
 *   - no automatic calibration (MCSM0 FS_AUTOCAL = 0): restarting the receiver is SIDLE,
 *     SFRX, SRX, about 0.1 ms instead of 0.9 ms. The synthesizer is calibrated at start,
 *     after a profile change and every CAL_EVERY_MS, only while nothing is being received.
 * Ending a packet by switching to fixed length (to stay in RX) was not used: it needs a
 * safety margin of 2-3 byte times (160-240 us) before the radio hunts again, longer than
 * the strobe restart. Sent LSB first, CC AA CC AA reads 33 55 33 55 MSB first: a 16-bit word
 * sent twice, which is exactly the CC1101's 30/32 sync mode (SYNC1/SYNC0 = 33 55).
 *
 * Commands on the port (one line each):
 *   P  PONG            V  banner + settings      S  counters
 *   F<0..6>  radio profile (Documentation/radio-profiles.md)
 *   Y<hhhh>  sync word (default 3355; try ccaa with M1)
 *   M<0|1>   bytes LSB first (0, default) or MSB first (1)
 *   R<0|1>   also print frames that fail the CRC, raw (default 0)
 */

#include <stdio.h>
#include <string.h>
#include "cdc_io.h"
#include "ccx.h"
#include "hub_config.h"
#include "pico/time.h"
#include "shelflink.h"
#include "shelfver.h"
#include "sniff.h"

#define ITF             CDC_SUBGHZ
#define OUT(...)        cdc_printf(ITF, __VA_ARGS__)
#define PARTNUM_CC1101  0x00
#define RSSI_OFFSET     74      /* SWRS061 table 31: 100 kBaud, 868 MHz */
#define RAW_MAX         255     /* longest capture: 20.4 ms at 100 kbit/s */
#define FRAME_MAX_MS    25      /* a capture with no closing flag ends here */
#define CAL_EVERY_MS    (5u * 60u * 1000u)
#define RESTART_GUARD_US 1000   /* IDLE this soon after SRX is the radio still starting */

static const ccx_t bus = {
    .spi = CC1101_SPI, .sck = CC1101_SCK, .mosi = CC1101_MOSI, .miso = CC1101_MISO, .cs = CC1101_CS,
};

/* FREQ2..0 = the top 24 bits of the AX5043 FREQA (same crystal, 2^16 vs 2^24 scale) */
static const struct { uint32_t freq; uint8_t fec; const char *mhz; } profiles[] = {
    { 0x21656A, 1, "868.300" },
    { 0x21717A, 1, "869.525" },
    { 0x2174AD, 1, "869.850" },
    { 0x21717A, 0, "869.525" },
    { 0x2174AD, 0, "869.850" },
    { 0x216372, 1, "868.100" },
    { 0x216762, 1, "868.500" },
};
#define N_PROFILES  (sizeof(profiles) / sizeof(profiles[0]))

/* SmartRF Studio's CC1101 868 MHz 100 kBaud preset at 26 MHz, as 2-FSK, with a fixed
 * packet length, no CRC and no whitening - check against SmartRF on the real module */
static const uint8_t regs[][2] = {
    { CCX_IOCFG2,   0x29 },
    { CCX_IOCFG0,   0x06 },
    { CCX_FIFOTHR,  0x47 },
    { CCX_PKTLEN,   0xFF },
    { CCX_PKTCTRL1, 0x00 },     /* no status bytes (RSSI is read at sync), no address check */
    { CCX_PKTCTRL0, 0x02 },     /* infinite length, no CRC, no whitening */
    { CCX_ADDR,     0x00 },
    { CCX_CHANNR,   0x00 },
    { CCX_FSCTRL1,  0x08 },     /* IF 203 kHz */
    { CCX_FSCTRL0,  0x00 },
    { CCX_MDMCFG4,  0x8B },     /* RX bandwidth 203 kHz, DRATE_E 11 */
    { CCX_MDMCFG3,  0xF8 },     /* DRATE_M 248: 99.97 kBaud */
    { CCX_MDMCFG2,  0x03 },     /* 2-FSK, DC filter on, 30/32 sync bits */
    { CCX_MDMCFG1,  0x22 },
    { CCX_MDMCFG0,  0xF8 },
    { CCX_DEVIATN,  0x40 },     /* 25.39 kHz */
    { CCX_MCSM2,    0x07 },
    { CCX_MCSM1,    0x0C },     /* RXOFF -> RX (never reached in infinite mode), TXOFF -> IDLE */
    { CCX_MCSM0,    0x08 },     /* FS_AUTOCAL never: calibrate() does it, PO_TIMEOUT 2 */
    { CCX_FOCCFG,   0x16 },
    { CCX_BSCFG,    0x6C },
    { CCX_AGCCTRL2, 0x43 },
    { CCX_AGCCTRL1, 0x40 },
    { CCX_AGCCTRL0, 0x91 },
    { CCX_FREND1,   0x56 },
    { CCX_FREND0,   0x10 },
    { CCX_FSCAL3,   0xE9 },
    { CCX_FSCAL2,   0x2A },
    { CCX_FSCAL1,   0x00 },
    { CCX_FSCAL0,   0x1F },
    { CCX_FSTEST,   0x59 },
    { CCX_TEST2,    0x81 },
    { CCX_TEST1,    0x35 },
    { CCX_TEST0,    0x09 },
};

static bool chip_ok;
static uint8_t chip_ver;
static unsigned profile = CC1101_PROFILE;
static uint16_t sync = 0x3355;
static bool msb_first;
static bool show_bad;
static absolute_time_t armed_at, cal_at, cap_t0;
static uint32_t n_sync, n_good, n_bad, n_noflag, n_ovf, n_cal, n_long;
static bool capturing;
static uint8_t raw[RAW_MAX];
static unsigned raw_len;
static int cap_rssi;

static char line[32];
static unsigned line_len;

/* back to sync search: no calibration, about 0.1 ms */
static void rx_arm(void)
{
    ccx_idle(&bus);
    ccx_strobe(&bus, CCX_SFRX);
    ccx_strobe(&bus, CCX_SRX);
    armed_at = get_absolute_time();
    capturing = false;
    raw_len = 0;
}

/* deaf for ~0.8 ms: only at start, after F / Y, and every CAL_EVERY_MS while quiet */
static void calibrate(void)
{
    ccx_calibrate(&bus);
    cal_at = get_absolute_time();
    n_cal++;
    rx_arm();
}

static void apply(void)
{
    uint32_t f = profiles[profile].freq;

    ccx_idle(&bus);
    ccx_write(&bus, CCX_FREQ2, (uint8_t)(f >> 16));
    ccx_write(&bus, CCX_FREQ1, (uint8_t)(f >> 8));
    ccx_write(&bus, CCX_FREQ0, (uint8_t)f);
    ccx_write(&bus, CCX_SYNC1, (uint8_t)(sync >> 8));
    ccx_write(&bus, CCX_SYNC0, (uint8_t)sync);
    calibrate();
}

void sniff_banner(void)
{
    OUT("*** ShelfKit sub-GHz sniffer (receive only) chip=cc1101 ver=%02x mcu=rp2350 "
        "fw=%u.%u.%u-%u\r\n", chip_ver, SHELF_FW_MAJOR, SHELF_FW_MINOR, SHELF_FW_PATCH,
        SHELF_FW_BUILD);
    if (!chip_ok) {
        OUT("radio init failed\r\n");
        return;
    }
    OUT("profile %u %s MHz %s, sync %04x, %s first, bad frames %s\r\n", profile,
        profiles[profile].mhz, profiles[profile].fec ? "FEC (cannot decode here)" : "uncoded",
        sync, msb_first ? "MSB" : "LSB", show_bad ? "shown" : "hidden");
}

bool sniff_init(void)
{
    uint8_t part;

    ccx_bus_init(&bus, CCX_SPI_HZ);
    chip_ok = false;
    if (!ccx_reset(&bus))
        return false;
    part = ccx_status(&bus, CCX_PARTNUM);
    chip_ver = ccx_status(&bus, CCX_VERSION);
    /* 0x14 genuine, 0x04 / 0x17 on some modules; 0x00 / 0xFF = nothing there */
    if (part != PARTNUM_CC1101 || chip_ver == 0x00 || chip_ver == 0xFF)
        return false;
    ccx_write_table(&bus, regs, sizeof(regs) / sizeof(regs[0]));
    chip_ok = true;
    apply();
    return true;
}

/* ── decoding ─────────────────────────────────────────────────────────── */

static inline int bit_at(const uint8_t *raw, unsigned i)
{
    return (raw[i >> 3] >> (7 - (i & 7))) & 1;      /* time order: MSB of each byte first */
}

static bool ones_run(const uint8_t *raw, unsigned i, unsigned nbits, unsigned run)
{
    unsigned k;

    if (i + run > nbits)
        return false;
    for (k = 0; k < run; k++)
        if (!bit_at(raw, i + k))
            return false;
    return true;
}

static bool is_flag(const uint8_t *raw, unsigned i, unsigned nbits)
{
    return i + 8 <= nbits && !bit_at(raw, i) && ones_run(raw, i + 1, nbits, 6) &&
           !bit_at(raw, i + 7);
}

/* Finds the frame in the raw bits: *start after the opening flags (byte aligned, as the
 * AX5043 sends them right after the 32-bit sync word), *end at the 0 that opens the
 * closing flag. False while no closing flag has arrived yet. */
static bool hdlc_bounds(const uint8_t *raw, unsigned nbits, unsigned *start, unsigned *end,
                        unsigned *flags_skipped)
{
    unsigned i = 0, e;

    *flags_skipped = 0;
    while (is_flag(raw, i, nbits)) {
        i += 8;
        (*flags_skipped)++;
    }
    for (e = i; e + 6 <= nbits; e++)
        if (ones_run(raw, e, nbits, 6))
            break;
    if (e + 6 > nbits || e == 0)
        return false;
    *start = i;
    *end = e - 1;
    return true;
}

/* HDLC: returns the de-stuffed byte count in out[], or -1 without a closing flag */
static int hdlc_decode(const uint8_t *raw, unsigned nbits, uint8_t *out, unsigned max,
                       unsigned *flags_skipped)
{
    unsigned i, end, nbit = 0, ones = 0, n = 0;

    if (!hdlc_bounds(raw, nbits, &i, &end, flags_skipped))
        return -1;

    memset(out, 0, max);
    for (; i < end; i++) {
        int b = bit_at(raw, i);

        if (!b && ones == 5) {              /* stuffed zero */
            ones = 0;
            continue;
        }
        ones = b ? ones + 1 : 0;
        if (n >= max)
            return -1;
        if (b)
            out[n] |= (uint8_t)(msb_first ? 0x80 >> nbit : 1 << nbit);
        if (++nbit == 8) {
            nbit = 0;
            n++;
        }
    }
    return (int)n;                          /* a partial last byte is dropped */
}

/* CRC-16 (0x8005) LSB first, init 0xFFFF, as the AX5043 and libmf crc_crc16() */
static uint16_t crc16(const uint8_t *p, unsigned n)
{
    uint16_t crc = 0xFFFF;
    unsigned i, k;

    for (i = 0; i < n; i++) {
        crc ^= p[i];
        for (k = 0; k < 8; k++)
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0xA001) : (uint16_t)(crc >> 1);
    }
    return crc;
}

/* "ok" when the residue over frame + CRC is 0xB001 (inverted CRC, the axradio check) or 0 */
static const char *crc_verdict(const uint8_t *f, unsigned n)
{
    uint16_t r;

    if (n < 3)
        return NULL;
    r = crc16(f, n);
    if (r == 0xB001)
        return "ok";
    if (r == 0x0000)
        return "ok-noinv";
    r = crc16(f + 1, n - 1);                /* CRC that leaves the length byte out */
    if (r == 0xB001)
        return "ok-nolen";
    if (r == 0x0000)
        return "ok-nolen-noinv";
    return NULL;
}

static void print_hex(const char *label, const uint8_t *p, unsigned n)
{
    char buf[2 * RAW_MAX + 16];
    unsigned i, k = 0;

    k += (unsigned)snprintf(buf, sizeof(buf), " %s=", label);
    for (i = 0; i < n && k + 3 < sizeof(buf); i++)
        k += (unsigned)snprintf(buf + k, sizeof(buf) - k, "%02x", p[i]);
    cdc_write(ITF, buf, k);
}

static void frame(const uint8_t *raw, unsigned nraw, int rssi, uint8_t lqi)
{
    static const char *const types[] = { "?", "POLL", "POLL_RSP", "DATA", "ACK", "WDATA" };
    static uint8_t f[RAW_MAX];         /* static: the main stack is only 2 KB */
    unsigned flags;
    int n = hdlc_decode(raw, nraw * 8, f, sizeof(f), &flags);
    const char *ok = n > 0 ? crc_verdict(f, (unsigned)n) : NULL;

    if (n < 0)
        n_noflag++;
    else if (ok)
        n_good++;
    else
        n_bad++;
    if (!ok && !show_bad)
        return;

    OUT("SNF rssi=%d lqi=%u flags=%u bytes=%d crc=%s", rssi, lqi, flags, n, ok ? ok : "bad");
    if (ok && n >= 1 + RADIO_ADDR_LEN_SNIFF + SL_HDR_LEN + 2) {
        const uint8_t *sl = f + 1 + RADIO_ADDR_LEN_SNIFF;
        uint8_t type = sl[0] & 0x0F;

        OUT(" len=%u dst=%04x net=%02x v=%u %s src=%04x seq=%02x%s", f[0],
            (unsigned)(f[1] | (f[2] << 8)), f[3], sl[0] >> 4,
            type < sizeof(types) / sizeof(types[0]) ? types[type] : "?",
            (unsigned)(sl[2] | (sl[3] << 8)), sl[4], (sl[1] & SL_F_RETRY) ? " retry" : "");
        print_hex("pl", sl + SL_HDR_LEN, (unsigned)n - (1 + RADIO_ADDR_LEN_SNIFF + SL_HDR_LEN + 2));
    } else if (n > 0) {
        print_hex("hex", f, (unsigned)n);
    }
    if (!ok)
        print_hex("raw", raw, nraw);
    OUT("\r\n");
}

/* ── commands ─────────────────────────────────────────────────────────── */

static int hexval(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static void command(void)
{
    unsigned v = 0, i;
    bool hex_ok = line_len > 1;

    for (i = 1; i < line_len; i++) {
        int d = hexval(line[i]);

        if (d < 0) {
            hex_ok = false;
            break;
        }
        v = (v << 4) | (unsigned)d;
    }
    switch (line[0]) {
    case 'P':
        OUT("PONG\r\n");
        return;
    case 'V':
        sniff_banner();
        return;
    case 'S':
        OUT("sync=%lu good=%lu bad=%lu noflag=%lu long=%lu ovf=%lu cal=%lu\r\n",
            (unsigned long)n_sync, (unsigned long)n_good, (unsigned long)n_bad,
            (unsigned long)n_noflag, (unsigned long)n_long, (unsigned long)n_ovf,
            (unsigned long)n_cal);
        return;
    case 'F':
        if (!hex_ok || v >= N_PROFILES)
            break;
        profile = v;
        break;
    case 'Y':
        if (!hex_ok || line_len != 5)
            break;
        sync = (uint16_t)v;
        break;
    case 'M':
        if (!hex_ok || v > 1)
            break;
        msb_first = v;
        OUT("OK\r\n");
        return;
    case 'R':
        if (!hex_ok || v > 1)
            break;
        show_bad = v;
        OUT("OK\r\n");
        return;
    default:
        OUT("ERR cmd\r\n");
        return;
    }
    if ((line[0] == 'F' || line[0] == 'Y') && hex_ok && chip_ok) {
        apply();
        sniff_banner();
        return;
    }
    OUT(chip_ok ? "ERR arg\r\n" : "ERR radio\r\n");
}

static void host_poll(void)
{
    int c;

    while ((c = cdc_getc(ITF)) >= 0) {
        if (c == '\n') {
            if (line_len)
                command();
            line_len = 0;
        } else if (c != '\r' && line_len < sizeof(line)) {
            line[line_len++] = (char)c;
        }
    }
}

void sniff_task(void)
{
    absolute_time_t now;
    unsigned start, end, flags, k;
    uint8_t st, n;
    bool done;

    if (cdc_opened(ITF))
        sniff_banner();
    host_poll();
    if (!chip_ok)
        return;

    now = get_absolute_time();
    st = ccx_status(&bus, CCX_MARCSTATE) & 0x1F;
    if (st == CCX_MS_RXOVF) {               /* the main loop was away for > 5 ms */
        n_ovf++;
        rx_arm();
        return;
    }
    if (st != CCX_MS_RX) {
        /* settling after SRX, or stopped: restart only a receiver that stays stopped */
        if (st == CCX_MS_IDLE && absolute_time_diff_us(armed_at, now) > RESTART_GUARD_US)
            rx_arm();
        return;
    }

    n = ccx_status(&bus, CCX_RXBYTES) & 0x7F;
    if (!capturing) {
        if (n == 0) {                       /* hunting for a sync word */
            if (absolute_time_diff_us(cal_at, now) > (int64_t)CAL_EVERY_MS * 1000)
                calibrate();
            return;
        }
        /* bytes only enter the FIFO after a sync word: a frame has started */
        capturing = true;
        cap_t0 = now;
        cap_rssi = (int8_t)ccx_status(&bus, CCX_RSSI) / 2 - RSSI_OFFSET;
        n_sync++;
    }

    /* stream out all but the last byte (SWRS061: never empty the RX FIFO mid-packet) */
    if (n > 1 && raw_len < RAW_MAX) {
        k = n - 1u;
        if (k > RAW_MAX - raw_len)
            k = RAW_MAX - raw_len;
        ccx_read_burst(&bus, CCX_FIFO, raw + raw_len, k);
        raw_len += k;
    }

    done = hdlc_bounds(raw, raw_len * 8, &start, &end, &flags);
    if (!done && raw_len < RAW_MAX && absolute_time_diff_us(cap_t0, now) < FRAME_MAX_MS * 1000)
        return;
    if (!done)
        n_long++;
    {
        uint8_t lqi = ccx_status(&bus, CCX_LQI) & 0x7F;
        static uint8_t copy[RAW_MAX];
        unsigned len = raw_len;

        memcpy(copy, raw, len);
        rx_arm();                           /* listen again first, then decode and print */
        frame(copy, len, cap_rssi, lqi);
    }
}
