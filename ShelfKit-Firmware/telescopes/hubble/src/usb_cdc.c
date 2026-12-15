/**
 * @file usb_cdc.c
 * @brief WCH CH552 USB 2.0 full-speed CDC-ACM device stack (SDCC)
 *
 * Endpoint layout (matches WCH CDC reference and ch55xduino):
 *   EP0: 64 B control (DMA @ XRAM 0x0000..0x003F)
 *   EP1: 16 B interrupt IN for CDC notifications (DMA @ XRAM 0x0040..0x004F, 0x81)
 *   EP2: 64 B bulk OUT + 64 B bulk IN (DMA @ XRAM 0x0050..0x00CF, 0x02 / 0x82)
 *
 * sdcc-project.json sets --xram-loc 0x00D0 --xram-size 816 so the linker never
 * overlaps normal XRAM variables with the fixed DMA buffers above.
 */

#include "board_config.h"
#include "usb_cdc.h"

#define EP0_SIZE            64u
#define EP2_SIZE            64u

/* Fixed XRAM DMA buffers (16-byte aligned, inside internal 1 KB XRAM 0x0000..0x03FF) */
static __xdata __at (0x0000) uint8_t ep0_buf[64];
static __xdata __at (0x0040) uint8_t ep1_buf[16];
static __xdata __at (0x0050) uint8_t ep2_buf[128]; /* [0..63] OUT RX, [64..127] IN TX */

/* USB setup packet view at ep0_buf[0..7] */
#define SETUP_REQ_TYPE      ep0_buf[0]
#define SETUP_REQ           ep0_buf[1]
#define SETUP_VAL_L         ep0_buf[2]
#define SETUP_VAL_H         ep0_buf[3]
#define SETUP_IDX_L         ep0_buf[4]
#define SETUP_IDX_H         ep0_buf[5]
#define SETUP_LEN_L         ep0_buf[6]
#define SETUP_LEN_H         ep0_buf[7]

/* Standard USB request codes */
#define USB_GET_STATUS          0x00
#define USB_CLEAR_FEATURE       0x01
#define USB_SET_FEATURE         0x03
#define USB_SET_ADDRESS         0x05
#define USB_GET_DESCRIPTOR      0x06
#define USB_GET_CONFIGURATION   0x08
#define USB_SET_CONFIGURATION   0x09
#define USB_GET_INTERFACE       0x0A
#define USB_SET_INTERFACE       0x0B

/* Descriptor types */
#define DESC_DEVICE             0x01
#define DESC_CONFIGURATION      0x02
#define DESC_STRING             0x03

/* CDC ACM class requests */
#define CDC_SET_LINE_CODING         0x20
#define CDC_GET_LINE_CODING         0x21
#define CDC_SET_CONTROL_LINE_STATE  0x22
#define CDC_SEND_BREAK              0x23

/* ── Descriptors ──────────────────────────────────────────────────────── */

static const __code uint8_t dev_desc[18] = {
    18, 0x01,                           /* bLength, bDescriptorType (Device) */
    0x00, 0x02,                         /* bcdUSB 2.00 */
    0x02, 0x00, 0x00,                   /* CDC Communications class */
    EP0_SIZE,                           /* bMaxPacketSize0 */
    (uint8_t)(USB_VID & 0xFF), (uint8_t)(USB_VID >> 8),
    (uint8_t)(USB_PID & 0xFF), (uint8_t)(USB_PID >> 8),
    0x00, 0x01,                         /* bcdDevice 1.00 */
    1, 2, 3,                            /* iManufacturer, iProduct, iSerialNumber */
    1                                   /* bNumConfigurations */
};

#define CFG_DESC_LEN 67u
static const __code uint8_t cfg_desc[CFG_DESC_LEN] = {
    /* Configuration descriptor */
    9, 0x02, CFG_DESC_LEN, 0x00, 2, 1, 0, 0x80, 50,     /* bus-powered, 100 mA */
    /* Interface 0: CDC ACM control */
    9, 0x04, 0, 0, 1, 0x02, 0x02, 0x01, 0,
    /* CDC functional descriptors */
    5, 0x24, 0x00, 0x10, 0x01,          /* Header (CDC 1.10) */
    5, 0x24, 0x01, 0x00, 1,             /* Call Management (data on IF 1) */
    4, 0x24, 0x02, 0x02,                /* ACM (line coding + control line state) */
    5, 0x24, 0x06, 0, 1,                /* Union (control IF 0, data IF 1) */
    /* EP1 IN interrupt (CDC notifications) */
    7, 0x05, 0x81, 0x03, 8, 0, 64,
    /* Interface 1: CDC Data */
    9, 0x04, 1, 0, 2, 0x0A, 0x00, 0x00, 0,
    /* EP2 OUT bulk */
    7, 0x05, 0x02, 0x02, EP2_SIZE, 0, 0,
    /* EP2 IN bulk */
    7, 0x05, 0x82, 0x02, EP2_SIZE, 0, 0
};

static const __code uint8_t str_lang[4] = { 4, 0x03, 0x09, 0x04 };  /* en-US */
static const __code char str_mfr[]  = "ShelfKit";
static const __code char str_prod[] = "ShelfKit Hubble (INA219)";
static const __code char str_ser[]  = "HUBBLE-CH552T";

/* ── Driver state ─────────────────────────────────────────────────────── */

static volatile uint8_t __data usb_cfg = 0;
static volatile uint8_t __data usb_dtr = 0;
static volatile uint8_t __data ep2_tx_busy = 0;
static volatile uint8_t __data ep2_need_zlp = 0;

static uint8_t __xdata setup_req;
static uint8_t __xdata setup_req_type;
static uint8_t __xdata setup_val_l;
static uint16_t __xdata setup_len;
static const __code uint8_t * __xdata ep0_tx_ptr;
static uint8_t __xdata ep0_tx_from_code;

static uint8_t __xdata line_coding[7] = {
    0x00, 0xC2, 0x01, 0x00,             /* 115200 baud (LE32) */
    0x00,                               /* 1 stop bit */
    0x00,                               /* no parity */
    0x08                                /* 8 data bits */
};

/* RX ring: host -> device (128 B so >= EP2_SIZE=64 B free check works cleanly) */
#define RX_RING_SIZE    128u
#define RX_RING_MASK    (RX_RING_SIZE - 1u)
static uint8_t __xdata rx_ring[RX_RING_SIZE];
static volatile uint8_t __data rx_head = 0;
static volatile uint8_t __data rx_tail = 0;
static volatile uint8_t __data rx_nacked = 0;

/* TX ring: device -> host (256 B, uint8_t indices wrap naturally mod 256!) */
#define TX_RING_SIZE    256u
static uint8_t __xdata tx_ring[TX_RING_SIZE];
static volatile uint8_t __data tx_head = 0;
static volatile uint8_t __data tx_tail = 0;
static volatile uint16_t __xdata tx_drop_cnt = 0;

/* ── Helpers ──────────────────────────────────────────────────────────── */

static uint8_t rx_free(void)
{
    return (uint8_t)(RX_RING_MASK - ((uint8_t)(rx_head - rx_tail) & RX_RING_MASK));
}

/* Kick EP2 IN from TX ring (called from USB ISR or with IE_USB masked) */
static void ep2_kick_tx(void)
{
    uint8_t avail;
    uint8_t n;
    uint8_t i;

    if (ep2_tx_busy || !usb_cfg) {
        return;
    }

    avail = (uint8_t)(tx_head - tx_tail);
    if (avail == 0) {
        if (ep2_need_zlp) {
            ep2_need_zlp = 0;
            ep2_tx_busy = 1;
            UEP2_T_LEN = 0;
            UEP2_CTRL = (UEP2_CTRL & (uint8_t)~MASK_UEP_T_RES) | UEP_T_RES_ACK;
        }
        return;
    }

    n = (avail > EP2_SIZE) ? EP2_SIZE : avail;
    for (i = 0; i < n; i++) {
        ep2_buf[64u + i] = tx_ring[tx_tail++];
    }
    ep2_need_zlp = (n == EP2_SIZE) ? 1u : 0u;
    ep2_tx_busy = 1;
    UEP2_T_LEN = n;
    UEP2_CTRL = (UEP2_CTRL & (uint8_t)~MASK_UEP_T_RES) | UEP_T_RES_ACK;
}

static uint8_t load_string_desc(const __code char *s)
{
    uint8_t n = 0;
    uint8_t pos = 2;

    while (s[n] != '\0' && pos < (EP0_SIZE - 1u)) {
        ep0_buf[pos++] = (uint8_t)s[n++];
        ep0_buf[pos++] = 0x00;
    }
    ep0_buf[0] = pos;
    ep0_buf[1] = DESC_STRING;
    return pos;
}

static void ep0_send_next_chunk(void)
{
    uint8_t n = (setup_len > EP0_SIZE) ? EP0_SIZE : (uint8_t)setup_len;
    uint8_t i;

    if (ep0_tx_from_code) {
        for (i = 0; i < n; i++) {
            ep0_buf[i] = *ep0_tx_ptr++;
        }
    }
    setup_len -= n;
    UEP0_T_LEN = n;
    UEP0_CTRL ^= bUEP_T_TOG;
}

static void handle_bus_reset(void)
{
    USB_DEV_AD = 0x00;
    usb_cfg = 0;
    usb_dtr = 0;
    ep2_tx_busy = 0;
    ep2_need_zlp = 0;
    rx_head = rx_tail = 0;
    rx_nacked = 0;
    tx_head = tx_tail = 0;

    UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
    UEP1_CTRL = bUEP_AUTO_TOG | UEP_T_RES_NAK;
    UEP2_CTRL = bUEP_AUTO_TOG | UEP_T_RES_NAK | UEP_R_RES_ACK;
}

static void handle_ep0_setup(void)
{
    uint8_t len = 0;
    uint8_t stall = 0;
    uint8_t i;

    if (USB_RX_LEN != 8u) {
        UEP0_T_LEN = 0;
        UEP0_CTRL = bUEP_R_TOG | bUEP_T_TOG | UEP_R_RES_STALL | UEP_T_RES_STALL;
        return;
    }

    setup_req_type = SETUP_REQ_TYPE;
    setup_req = SETUP_REQ;
    setup_val_l = SETUP_VAL_L;
    setup_len = ((uint16_t)SETUP_LEN_H << 8) | SETUP_LEN_L;
    ep0_tx_from_code = 0;

    if ((setup_req_type & 0x60u) == 0x20u) {
        /* CDC Class requests */
        switch (setup_req) {
        case CDC_GET_LINE_CODING:
            for (i = 0; i < 7u; i++) {
                ep0_buf[i] = line_coding[i];
            }
            len = 7u;
            break;
        case CDC_SET_LINE_CODING:
            /* 7 bytes arrive in EP0 OUT data stage */
            len = 0;
            break;
        case CDC_SET_CONTROL_LINE_STATE:
            usb_dtr = (setup_val_l & 0x01u) ? 1u : 0u;
            len = 0;
            break;
        case CDC_SEND_BREAK:
            len = 0;
            break;
        default:
            stall = 1;
            break;
        }
    } else if ((setup_req_type & 0x60u) == 0x00u) {
        /* Standard USB requests */
        switch (setup_req) {
        case USB_GET_DESCRIPTOR:
            switch (SETUP_VAL_H) {
            case DESC_DEVICE:
                ep0_tx_ptr = dev_desc;
                ep0_tx_from_code = 1;
                len = sizeof(dev_desc);
                break;
            case DESC_CONFIGURATION:
                ep0_tx_ptr = cfg_desc;
                ep0_tx_from_code = 1;
                len = CFG_DESC_LEN;
                break;
            case DESC_STRING:
                if (setup_val_l == 0) {
                    ep0_tx_ptr = str_lang;
                    ep0_tx_from_code = 1;
                    len = sizeof(str_lang);
                } else if (setup_val_l == 1) {
                    len = load_string_desc(str_mfr);
                } else if (setup_val_l == 2) {
                    len = load_string_desc(str_prod);
                } else if (setup_val_l == 3) {
                    len = load_string_desc(str_ser);
                } else {
                    stall = 1;
                }
                break;
            default:
                stall = 1;
                break;
            }
            if (!stall) {
                if (setup_len > len) {
                    setup_len = len;
                }
                len = (setup_len > EP0_SIZE) ? EP0_SIZE : (uint8_t)setup_len;
                if (ep0_tx_from_code) {
                    for (i = 0; i < len; i++) {
                        ep0_buf[i] = *ep0_tx_ptr++;
                    }
                }
                setup_len -= len;
            }
            break;

        case USB_SET_ADDRESS:
            /* Address takes effect after status IN stage completes */
            len = 0;
            break;

        case USB_GET_CONFIGURATION:
            ep0_buf[0] = usb_cfg;
            len = 1;
            break;

        case USB_SET_CONFIGURATION:
            usb_cfg = setup_val_l;
            ep2_tx_busy = 0;
            ep2_need_zlp = 0;
            UEP1_CTRL = bUEP_AUTO_TOG | UEP_T_RES_NAK;
            UEP2_CTRL = bUEP_AUTO_TOG | UEP_T_RES_NAK | UEP_R_RES_ACK;
            len = 0;
            break;

        case USB_GET_STATUS:
            ep0_buf[0] = 0x00;
            ep0_buf[1] = 0x00;
            len = 2;
            break;

        case USB_CLEAR_FEATURE:
            if ((setup_req_type & 0x1Fu) == 0x02u && setup_val_l == 0x00u) {
                /* ENDPOINT_HALT */
                switch (SETUP_IDX_L) {
                case 0x81:
                    UEP1_CTRL = (UEP1_CTRL & (uint8_t)~(bUEP_T_TOG | MASK_UEP_T_RES)) | UEP_T_RES_NAK;
                    break;
                case 0x82:
                    ep2_tx_busy = 0;
                    UEP2_CTRL = (UEP2_CTRL & (uint8_t)~(bUEP_T_TOG | MASK_UEP_T_RES)) | UEP_T_RES_NAK;
                    break;
                case 0x02:
                    UEP2_CTRL = (UEP2_CTRL & (uint8_t)~(bUEP_R_TOG | MASK_UEP_R_RES)) | UEP_R_RES_ACK;
                    break;
                default:
                    stall = 1;
                    break;
                }
            }
            len = 0;
            break;

        case USB_SET_FEATURE:
            if ((setup_req_type & 0x1Fu) == 0x02u && setup_val_l == 0x00u) {
                switch (SETUP_IDX_L) {
                case 0x81:
                    UEP1_CTRL = (UEP1_CTRL & (uint8_t)~MASK_UEP_T_RES) | UEP_T_RES_STALL;
                    break;
                case 0x82:
                    UEP2_CTRL = (UEP2_CTRL & (uint8_t)~MASK_UEP_T_RES) | UEP_T_RES_STALL;
                    break;
                case 0x02:
                    UEP2_CTRL = (UEP2_CTRL & (uint8_t)~MASK_UEP_R_RES) | UEP_R_RES_STALL;
                    break;
                default:
                    stall = 1;
                    break;
                }
            }
            len = 0;
            break;

        case USB_GET_INTERFACE:
            ep0_buf[0] = 0x00;
            len = 1;
            break;

        case USB_SET_INTERFACE:
            len = 0;
            break;

        default:
            stall = 1;
            break;
        }
    } else {
        stall = 1;
    }

    if (stall) {
        UEP0_T_LEN = 0;
        UEP0_CTRL = bUEP_R_TOG | bUEP_T_TOG | UEP_R_RES_STALL | UEP_T_RES_STALL;
    } else {
        if ((setup_req_type & 0x80u) != 0) {
            /* Device-to-host: clamp to wLength for non-GET_DESCRIPTOR responses */
            if (setup_req != USB_GET_DESCRIPTOR && setup_len < len) {
                len = (uint8_t)setup_len;
            }
            UEP0_T_LEN = len;
            UEP0_CTRL = bUEP_R_TOG | bUEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_ACK;
        } else {
            /* Host-to-device: expect OUT data (if setup_len > 0) or send status ZLP */
            UEP0_T_LEN = 0;
            UEP0_CTRL = bUEP_R_TOG | bUEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_ACK;
        }
    }
}

/* ── USB ISR ──────────────────────────────────────────────────────────── */

void usb_isr(void) __interrupt(INT_NO_USB)
{
    uint8_t st;
    uint8_t i, n;

    if (UIF_TRANSFER) {
        st = USB_INT_ST;
        switch (st & (MASK_UIS_TOKEN | MASK_UIS_ENDP)) {

        case UIS_TOKEN_SETUP | 0:
            handle_ep0_setup();
            break;

        case UIS_TOKEN_IN | 0:
            switch (setup_req) {
            case USB_GET_DESCRIPTOR:
                if (setup_len > 0) {
                    ep0_send_next_chunk();
                } else {
                    UEP0_T_LEN = 0;
                    UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
                }
                break;
            case USB_SET_ADDRESS:
                USB_DEV_AD = (USB_DEV_AD & 0x80u) | (setup_val_l & MASK_USB_ADDR);
                UEP0_T_LEN = 0;
                UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
                break;
            default:
                UEP0_T_LEN = 0;
                UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
                break;
            }
            break;

        case UIS_TOKEN_OUT | 0:
            if (setup_req == CDC_SET_LINE_CODING && USB_RX_LEN >= 7u) {
                for (i = 0; i < 7u; i++) {
                    line_coding[i] = ep0_buf[i];
                }
                UEP0_T_LEN = 0;
                UEP0_CTRL = bUEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_ACK;
            } else {
                UEP0_T_LEN = 0;
                UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
            }
            break;

        case UIS_TOKEN_IN | 1:
            UEP1_T_LEN = 0;
            UEP1_CTRL = (UEP1_CTRL & (uint8_t)~MASK_UEP_T_RES) | UEP_T_RES_NAK;
            break;

        case UIS_TOKEN_IN | 2:
            UEP2_T_LEN = 0;
            UEP2_CTRL = (UEP2_CTRL & (uint8_t)~MASK_UEP_T_RES) | UEP_T_RES_NAK;
            ep2_tx_busy = 0;
            ep2_kick_tx();
            break;

        case UIS_TOKEN_OUT | 2:
            if (U_TOG_OK) {
                n = USB_RX_LEN;
                if (n > EP2_SIZE) {
                    n = EP2_SIZE;
                }
                for (i = 0; i < n; i++) {
                    uint8_t next = (uint8_t)((rx_head + 1u) & RX_RING_MASK);
                    if (next != rx_tail) {
                        rx_ring[rx_head] = ep2_buf[i];
                        rx_head = next;
                    }
                }
                /* If less than one full packet of space remains, NAK host until main drains */
                if (rx_free() < EP2_SIZE) {
                    rx_nacked = 1;
                    UEP2_CTRL = (UEP2_CTRL & (uint8_t)~MASK_UEP_R_RES) | UEP_R_RES_NAK;
                }
            }
            break;

        default:
            break;
        }
        UIF_TRANSFER = 0;
    } else if (UIF_BUS_RST) {
        handle_bus_reset();
        UIF_SUSPEND = 0;
        UIF_TRANSFER = 0;
        UIF_BUS_RST = 0;
    } else if (UIF_SUSPEND) {
        UIF_SUSPEND = 0;
    } else {
        /* Clear any unexpected W0C interrupt flag (e.g. UIF_FIFO_OV) */
        USB_INT_FG = 0x00;
    }
}

/* ── Public API ───────────────────────────────────────────────────────── */

void usb_cdc_init(void)
{
    IE_USB = 0;
    USB_CTRL = 0x00;

    /* Endpoint DMA base addresses (XRAM) */
    UEP0_DMA = (uint16_t)ep0_buf;
    UEP1_DMA = (uint16_t)ep1_buf;
    UEP2_DMA = (uint16_t)ep2_buf;

    /* EP1: TX only (notification); EP2: RX + TX (64 B + 64 B single-buffer split) */
    UEP4_1_MOD = bUEP1_TX_EN;
    UEP2_3_MOD = bUEP2_RX_EN | bUEP2_TX_EN;

    handle_bus_reset();

    /* Enable device mode, internal D+ pull-up, auto-NAK during ISR, and DMA */
    USB_CTRL = bUC_DEV_PU_EN | bUC_INT_BUSY | bUC_DMA_EN;
    UDEV_CTRL = bUD_PD_DIS | bUD_PORT_EN;

    USB_INT_FG = 0x00;
    USB_INT_EN = bUIE_SUSPEND | bUIE_TRANSFER | bUIE_BUS_RST;
    IE_USB = 1;
}

void usb_cdc_detach(void)
{
    IE_USB = 0;
    USB_INT_EN = 0x00;
    USB_CTRL = bUC_RESET_SIE | bUC_CLR_ALL;
    UDEV_CTRL = bUD_PD_DIS;
    usb_cfg = 0;
    usb_dtr = 0;
}

uint8_t usb_cdc_configured(void)
{
    return usb_cfg != 0;
}

uint8_t usb_cdc_dtr(void)
{
    return usb_cfg != 0 && usb_dtr != 0;
}

int16_t usb_cdc_getc(void)
{
    uint8_t c;

    if (rx_head == rx_tail) {
        return -1;
    }
    IE_USB = 0;
    c = rx_ring[rx_tail];
    rx_tail = (uint8_t)((rx_tail + 1u) & RX_RING_MASK);
    if (rx_nacked && rx_free() >= EP2_SIZE) {
        rx_nacked = 0;
        UEP2_CTRL = (UEP2_CTRL & (uint8_t)~MASK_UEP_R_RES) | UEP_R_RES_ACK;
    }
    IE_USB = 1;
    return (int16_t)c;
}

void usb_cdc_putc(uint8_t c)
{
    uint8_t next;

    if (!usb_cfg || !usb_dtr) {
        return;
    }

    IE_USB = 0;
    next = (uint8_t)(tx_head + 1u);
    if (next == tx_tail) {
        /* Buffer full: kick TX if idle and count drop so sampling never blocks */
        tx_drop_cnt++;
        ep2_kick_tx();
        IE_USB = 1;
        return;
    }
    tx_ring[tx_head] = c;
    tx_head = next;
    /* Start transmitting as soon as a full USB packet or newline is ready */
    if (!ep2_tx_busy && (c == '\n' || (uint8_t)(tx_head - tx_tail) >= EP2_SIZE)) {
        ep2_kick_tx();
    }
    IE_USB = 1;
}

void usb_cdc_puts(const __code char *s)
{
    while (*s) {
        usb_cdc_putc((uint8_t)*s++);
    }
}

void usb_cdc_flush(void)
{
    if (!usb_cfg || !usb_dtr) {
        return;
    }
    IE_USB = 0;
    ep2_kick_tx();
    IE_USB = 1;
}

uint16_t usb_cdc_tx_dropped(void)
{
    uint16_t v;
    IE_USB = 0;
    v = tx_drop_cnt;
    IE_USB = 1;
    return v;
}
