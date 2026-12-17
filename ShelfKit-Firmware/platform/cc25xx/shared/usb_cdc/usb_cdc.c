/**
 * @file usb_cdc.c
 * @brief USB CDC-ACM device on the CC2531, see usb_cdc.h
 *
 * Register use from the CC253x User's Guide (SWRU191), chapter "USB Controller":
 * - USBCTRL: PLL_EN (bit 1) and USB_EN (bit 0) together, then wait PLL_LOCKED (bit 7)
 * - USBCIF / USBIIF / USBOIF are cleared by reading them
 * - EP0 (USBINDEX 0) USBCS0: OUTPKT_RDY 0x01, INPKT_RDY 0x02, SENT_STALL 0x04, DATA_END 0x08,
 *   SETUP_END 0x10, SEND_STALL 0x20, CLR_OUTPKT_RDY 0x40, CLR_SETUP_END 0x80
 * - IN endpoints USBCSIL: INPKT_RDY 0x01, FLUSH_PACKET 0x08, CLR_DATA_TOG 0x40
 * - OUT endpoints USBCSOL: OUTPKT_RDY 0x01, FLUSH_PACKET 0x10, CLR_DATA_TOG 0x80
 * - USBMAXI / USBMAXO count in units of 8 bytes; FIFO sizes EP0 32, EP2 64, EP4 256 bytes
 */

#include "cc_hal.h"
#include "usb_cdc.h"

#define CS0_OUTPKT_RDY      0x01
#define CS0_INPKT_RDY       0x02
#define CS0_SENT_STALL      0x04
#define CS0_DATA_END        0x08
#define CS0_SETUP_END       0x10
#define CS0_SEND_STALL      0x20
#define CS0_CLR_OUTPKT_RDY  0x40
#define CS0_CLR_SETUP_END   0x80

#define CSIL_INPKT_RDY      0x01
#define CSIL_FLUSH          0x08
#define CSIL_CLR_DATA_TOG   0x40
#define CSOL_OUTPKT_RDY     0x01
#define CSOL_FLUSH          0x10
#define CSOL_CLR_DATA_TOG   0x80

#define EP0_SIZE            32
#define BULK_SIZE           64
#define EP_DATA             4
#define EP_NOTIFY           2

enum { EP0_IDLE, EP0_TX, EP0_RX };

/* ── descriptors ──────────────────────────────────────────────────────── */

static const uint8_t __code dev_desc[18] = {
    18, 1, 0x00, 0x02,                  /* USB 2.0 */
    0x02, 0x00, 0x00,                   /* class CDC (communications) */
    EP0_SIZE,
    (uint8_t)USB_VID, (uint8_t)(USB_VID >> 8),
    (uint8_t)USB_PID, (uint8_t)(USB_PID >> 8),
    0x00, 0x01,                         /* device release 1.00 */
    1, 2, 3,                            /* manufacturer, product, serial strings */
    1                                   /* one configuration */
};

#define CFG_LEN 67
static const uint8_t __code cfg_desc[CFG_LEN] = {
    9, 2, CFG_LEN, 0, 2, 1, 0, 0x80, 50,           /* configuration: 2 interfaces, 100 mA */
    9, 4, 0, 0, 1, 0x02, 0x02, 0x01, 0,            /* interface 0: CDC ACM, AT commands */
    5, 0x24, 0x00, 0x10, 0x01,                     /* header, CDC 1.10 */
    5, 0x24, 0x01, 0x00, 1,                        /* call management: data on interface 1 */
    4, 0x24, 0x02, 0x02,                           /* ACM: line coding + control lines */
    5, 0x24, 0x06, 0, 1,                           /* union: master 0, slave 1 */
    7, 5, 0x80 | EP_NOTIFY, 0x03, 8, 0, 64,        /* EP2 IN interrupt, 8 B */
    9, 4, 1, 0, 2, 0x0A, 0x00, 0x00, 0,            /* interface 1: CDC data */
    7, 5, EP_DATA, 0x02, BULK_SIZE, 0, 0,          /* EP4 OUT bulk */
    7, 5, 0x80 | EP_DATA, 0x02, BULK_SIZE, 0, 0    /* EP4 IN bulk */
};

static const uint8_t __code str0[4] = {4, 3, 0x09, 0x04};      /* English (US) */
static const char __code str_mfr[] = "ShelfKit";
static const char __code str_prod[] = "ShelfKit Juno (CC2531)";
static const char __code str_serial_prefix[] = "JUNO-";

/* ── state ────────────────────────────────────────────────────────────── */

static uint8_t __xdata ep0_state;
static const uint8_t *tx_ptr;           /* generic pointer: code or xdata */
static uint8_t __xdata tx_left;
static uint8_t __xdata tx_zlp;
static uint8_t __xdata configured;
uint8_t __xdata usb_cdc_cfg_seen;       /* diagnostics: SET_CONFIGURATION (1..) / bus resets after it (0x80) */
uint8_t __xdata usb_cdc_n_reset, usb_cdc_n_setcfg, usb_cdc_n_setup;
static uint8_t __xdata dtr;
static uint8_t __xdata line_coding[7] = {0x00, 0xC2, 0x01, 0x00, 0, 0, 8};   /* 115200 8N1 */
static uint8_t __xdata small[2];
static uint8_t __xdata str_buf[2 + 2 * 32];

static uint8_t __xdata rx_ring[256];
static uint8_t __xdata rx_head, rx_tail;
#define TX_RING 512
static uint8_t __xdata tx_ring[TX_RING];
static uint16_t __xdata txr_head, txr_tail;
static uint8_t __xdata tx_dropping;

/* ── helpers ──────────────────────────────────────────────────────────── */

static void pullup(uint8_t on)
{
#if USB_PULLUP_PIN != 0xFF
#define PU_MASK ((uint8_t)(1u << (USB_PULLUP_PIN & 7)))
#if (USB_PULLUP_PIN >> 4) == 0
    P0SEL &= (uint8_t)~PU_MASK; P0DIR |= PU_MASK;
    if (on) P0 |= PU_MASK; else P0 &= (uint8_t)~PU_MASK;
#elif (USB_PULLUP_PIN >> 4) == 1
    P1SEL &= (uint8_t)~PU_MASK; P1DIR |= PU_MASK;
    if (on) P1 |= PU_MASK; else P1 &= (uint8_t)~PU_MASK;
#else
    P2DIR |= PU_MASK;
    if (on) P2 |= PU_MASK; else P2 &= (uint8_t)~PU_MASK;
#endif
#else
    (void)on;
#endif
}

static uint8_t hexch(uint8_t n)
{
    return (uint8_t)(n < 10 ? '0' + n : 'A' + n - 10);
}

/* String descriptor n into str_buf (UTF-16LE). 3 = serial: "JUNO-" + the chip's IEEE address
 * from the information page (XDATA 0x780C, 8 bytes, LSB first), e.g. JUNO-00124B001CD4A8B5,
 * so every stick gets its own stable COM port. Windows caches COM numbers by (VID, PID,
 * serial): the prefix makes it enumerate a Juno as a fresh device and pick a free port. */
static uint8_t build_string(uint8_t n)
{
    uint8_t len = 0, i;
    const char __code *s = 0;

    if (n == 1)
        s = str_mfr;
    else if (n == 2)
        s = str_prod;
    if (s) {
        while (s[len] && len < 32) {
            str_buf[2 + 2 * len] = (uint8_t)s[len];
            str_buf[3 + 2 * len] = 0;
            len++;
        }
    } else if (n == 3) {
        const uint8_t __xdata *ieee = (const uint8_t __xdata *)0x780C;
        for (i = 0; str_serial_prefix[i]; i++) {
            str_buf[2 + 2 * i] = (uint8_t)str_serial_prefix[i];
            str_buf[3 + 2 * i] = 0;
        }
        len = i;
        for (i = 0; i < 8; i++) {
            uint8_t b = ieee[7 - i];
            str_buf[2 + 2 * len] = hexch((uint8_t)(b >> 4));
            str_buf[3 + 2 * len] = 0;
            str_buf[4 + 2 * len] = hexch((uint8_t)(b & 0x0F));
            str_buf[5 + 2 * len] = 0;
            len += 2;
        }
    } else {
        return 0;
    }
    str_buf[0] = (uint8_t)(2 + 2 * len);
    str_buf[1] = 3;
    return str_buf[0];
}

static void ep0_tx(void)
{
    uint8_t n = tx_left > EP0_SIZE ? EP0_SIZE : tx_left;
    uint8_t i;

    for (i = 0; i < n; i++)
        USBF0 = *tx_ptr++;
    tx_left -= n;
    if (tx_left == 0 && !(n == EP0_SIZE && tx_zlp)) {
        USBCS0 = CS0_INPKT_RDY | CS0_DATA_END;
        ep0_state = EP0_IDLE;
    } else {
        if (tx_left == 0)
            tx_zlp = 0;                 /* the next packet is the empty one */
        USBCS0 = CS0_INPKT_RDY;
        ep0_state = EP0_TX;
    }
}

static void ep0_send(const uint8_t *p, uint16_t len, uint16_t wlength)
{
    if (len > wlength)
        len = wlength;
    tx_ptr = p;
    tx_left = (uint8_t)len;
    tx_zlp = (uint8_t)(len < wlength && (len % EP0_SIZE) == 0);
    USBCS0 = CS0_CLR_OUTPKT_RDY;
    ep0_tx();
}

static void ep0_ack(void)
{
    USBCS0 = CS0_CLR_OUTPKT_RDY | CS0_DATA_END;
}

static void ep0_stall(void)
{
    USBCS0 = CS0_CLR_OUTPKT_RDY | CS0_SEND_STALL;
    ep0_state = EP0_IDLE;
}

static void configure_endpoints(void)
{
    USBINDEX = EP_NOTIFY;
    USBMAXI = 1;                        /* 8 bytes */
    USBCSIH = 0;
    USBCSIL = CSIL_CLR_DATA_TOG | CSIL_FLUSH;

    USBINDEX = EP_DATA;
    USBMAXI = BULK_SIZE / 8;
    USBCSIH = 0;                        /* single buffered, bulk */
    USBCSIL = CSIL_CLR_DATA_TOG | CSIL_FLUSH;
    USBMAXO = BULK_SIZE / 8;
    USBCSOH = 0;
    USBCSOL = CSOL_CLR_DATA_TOG | CSOL_FLUSH;
    USBINDEX = 0;
}

static void setup(void)
{
    uint8_t req_type, req;
    uint16_t value, wlength;
    uint8_t b[8], i;

    usb_cdc_n_setup++;
    for (i = 0; i < 8; i++)
        b[i] = USBF0;
    req_type = b[0];
    req = b[1];
    value = (uint16_t)b[2] | ((uint16_t)b[3] << 8);
    wlength = (uint16_t)b[6] | ((uint16_t)b[7] << 8);

    if ((req_type & 0x60) == 0x00) {            /* standard */
        switch (req) {
        case 6:                                 /* GET_DESCRIPTOR */
            switch (value >> 8) {
            case 1:
                ep0_send(dev_desc, sizeof dev_desc, wlength);
                return;
            case 2:
                ep0_send(cfg_desc, CFG_LEN, wlength);
                return;
            case 3:
                if ((value & 0xFF) == 0) {
                    ep0_send(str0, sizeof str0, wlength);
                    return;
                }
                i = build_string((uint8_t)value);
                if (i) {
                    ep0_send(str_buf, i, wlength);
                    return;
                }
                break;
            }
            break;
        case 5:                                 /* SET_ADDRESS: applied after the status stage */
            USBADDR = (uint8_t)(value & 0x7F);
            ep0_ack();
            return;
        case 9:                                 /* SET_CONFIGURATION */
            configured = (uint8_t)(value & 0xFF);
            usb_cdc_cfg_seen |= 1;
            usb_cdc_n_setcfg++;
            if (configured)
                configure_endpoints();
            ep0_ack();
            return;
        case 8:                                 /* GET_CONFIGURATION */
            small[0] = configured;
            ep0_send(small, 1, wlength);
            return;
        case 0:                                 /* GET_STATUS */
            small[0] = 0;
            small[1] = 0;
            ep0_send(small, 2, wlength);
            return;
        case 10:                                /* GET_INTERFACE */
            small[0] = 0;
            ep0_send(small, 1, wlength);
            return;
        case 1:                                 /* CLEAR_FEATURE */
        case 3:                                 /* SET_FEATURE */
        case 11:                                /* SET_INTERFACE */
            ep0_ack();
            return;
        }
    } else if ((req_type & 0x60) == 0x20) {     /* class (CDC) */
        switch (req) {
        case 0x20:                              /* SET_LINE_CODING: 7 bytes follow */
            USBCS0 = CS0_CLR_OUTPKT_RDY;
            ep0_state = EP0_RX;
            return;
        case 0x21:                              /* GET_LINE_CODING */
            ep0_send(line_coding, 7, wlength);
            return;
        case 0x22:                              /* SET_CONTROL_LINE_STATE */
            dtr = (uint8_t)(value & 1);
            ep0_ack();
            return;
        case 0x23:                              /* SEND_BREAK */
            ep0_ack();
            return;
        }
    }
    ep0_stall();
}

static void ep0_service(void)
{
    uint8_t cs, n, i;

    USBINDEX = 0;
    cs = USBCS0;
    if (cs & CS0_SENT_STALL) {
        USBCS0 = 0;                     /* SENT_STALL is cleared by writing 0 */
        ep0_state = EP0_IDLE;
    }
    if (cs & CS0_SETUP_END) {
        USBCS0 = CS0_CLR_SETUP_END;     /* the host gave up on the last transfer */
        ep0_state = EP0_IDLE;
    }
    if (ep0_state == EP0_TX) {
        if (!(cs & CS0_INPKT_RDY))
            ep0_tx();
        return;
    }
    if (!(cs & CS0_OUTPKT_RDY))
        return;
    if (ep0_state == EP0_RX) {
        n = USBCNT0;
        for (i = 0; i < n; i++) {
            uint8_t v = USBF0;
            if (i < sizeof line_coding)
                line_coding[i] = v;
        }
        ep0_ack();
        ep0_state = EP0_IDLE;
        return;
    }
    setup();
}

static void bulk_service(void)
{
    uint16_t n, i;
    uint8_t c;

    USBINDEX = EP_DATA;

    /* host -> device, only when a whole packet fits: otherwise USB holds it (NAK) */
    if (USBCSOL & CSOL_OUTPKT_RDY) {
        n = (uint16_t)USBCNTL | ((uint16_t)USBCNTH << 8);
        if ((uint8_t)(rx_tail - rx_head - 1) >= n) {
            for (i = 0; i < n; i++)
                rx_ring[rx_head++] = USBF4;
            USBCSOL = 0;                /* OUTPKT_RDY = 0: hand the buffer back */
        }
    }

    /* device -> host */
    if (txr_head != txr_tail && !(USBCSIL & CSIL_INPKT_RDY)) {
        for (c = 0; c < BULK_SIZE && txr_tail != txr_head; c++) {
            USBF4 = tx_ring[txr_tail];
            txr_tail = (uint16_t)((txr_tail + 1) % TX_RING);
        }
        USBCSIL = CSIL_INPKT_RDY;
    }
    USBINDEX = 0;
}

/* ── API ──────────────────────────────────────────────────────────────── */

void usb_cdc_init(void)
{
    uint16_t t0, n;

    pullup(0);
    USBCTRL = 0x03;                     /* PLL_EN | USB_EN together, as TI's usb framework */
    t0 = cc_ms();
    for (n = 0; !(USBCTRL & 0x80) && n < 60000u; n++)   /* PLL_LOCKED; bounded without the timer too */
        if ((uint16_t)(cc_ms() - t0) >= 100)
            break;
    (void)USBCIF;
    (void)USBIIF;
    (void)USBOIF;
    configured = 0;
    ep0_state = EP0_IDLE;
    rx_head = rx_tail = 0;
    txr_head = txr_tail = 0;
#ifdef HUB_BOOT_DIAG
    configure_endpoints();
#endif
    pullup(1);                          /* the host sees the device now */
}

void usb_cdc_poll(void)
{
    uint8_t cif = USBCIF;
    uint8_t iif = USBIIF;

    (void)USBOIF;
    if (cif & 0x04) {                   /* RSTIF: bus reset, start over */
        usb_cdc_n_reset++;
        if (configured)
            usb_cdc_cfg_seen |= 0x80;
        configured = 0;
        dtr = 0;
        ep0_state = EP0_IDLE;
        txr_head = txr_tail = 0;
    }
    if ((iif & 0x01) || ep0_state != EP0_IDLE)
        ep0_service();
    else {
        USBINDEX = 0;
        if (USBCS0 & (CS0_OUTPKT_RDY | CS0_SETUP_END | CS0_SENT_STALL))
            ep0_service();              /* a flag read away by an earlier poll */
    }
#ifdef HUB_BOOT_DIAG
    if (1)                                  /* diag: data path always on (endpoints set up at init) */
#else
    if (configured)
#endif
        bulk_service();
}

int16_t usb_cdc_getc(void)
{
    if (rx_tail == rx_head)
        return -1;
    return rx_ring[rx_tail++];
}

uint8_t usb_cdc_waiting(void)
{
    return rx_tail != rx_head;
}

void usb_cdc_putc(uint8_t c)
{
    uint16_t next = (uint16_t)((txr_head + 1) % TX_RING);
    uint16_t t0;

#ifdef HUB_BOOT_DIAG
    if (0)
#else
    if (!configured)
#endif
        return;
    if (next == txr_tail) {
        if (tx_dropping)
            return;                     /* the host is not reading: do not stall per byte */
        t0 = cc_ms();
        while (next == txr_tail) {
            usb_cdc_poll();
            if ((uint16_t)(cc_ms() - t0) > 20) {
                tx_dropping = 1;
                return;
            }
        }
    }
    tx_dropping = 0;
    tx_ring[txr_head] = c;
    txr_head = next;
}

uint8_t usb_cdc_configured(void)
{
    return configured;
}

uint8_t usb_cdc_dtr(void)
{
    return dtr;
}
