/**
 * @file ble_gatt.c
 * @brief L2CAP, ATT server and the ShelfKit GATT service (see ble_gatt.h)
 */
#include "ble_gatt.h"
#include "ble_ll.h"
#include <string.h>

#define CID_ATT         4u
#define CID_SIGNAL      5u
#define CID_SMP         6u

#define ATT_ERROR_RSP       0x01u
#define ERR_INVALID_HANDLE  0x01u
#define ERR_READ_NOT_PERM   0x02u
#define ERR_WRITE_NOT_PERM  0x03u
#define ERR_INVALID_PDU     0x04u
#define ERR_NOT_SUPPORTED   0x06u
#define ERR_INVALID_OFFSET  0x07u
#define ERR_NOT_FOUND       0x0Au
#define ERR_BAD_LENGTH      0x0Du
#define ERR_GROUP_TYPE      0x10u

const uint8_t gatt_uuid_base[16] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x54, 0x49, 0x4B, 0x46, 0x4C, 0x45, 0x48, 0x53
};

/* ── attribute table ────────────────────────────────────────────────────── */

enum {
    H_GAP = 1, H_NAME_D, H_NAME, H_APPEAR_D, H_APPEAR,
    H_GATT,
    H_SHELF, H_INFO_D, H_INFO, H_MSG_D, H_MSG, H_STATUS_D, H_STATUS, H_STATUS_CCC,
    H_LAST = H_STATUS_CCC
};

#define P_READ      0x02u
#define P_WRITE_NR  0x04u
#define P_WRITE     0x08u
#define P_NOTIFY    0x10u

struct attr {
    uint16_t uuid16;                            /* 0: a ShelfKit 128-bit UUID */
    uint8_t  uuid_shelf;
    uint8_t  perm;                              /* P_READ, P_WRITE, P_WRITE_NR */
};

static const struct attr attrs[H_LAST + 1] = {
    [H_GAP]        = { 0x2800, 0, P_READ },
    [H_NAME_D]     = { 0x2803, 0, P_READ },
    [H_NAME]       = { 0x2A00, 0, P_READ },
    [H_APPEAR_D]   = { 0x2803, 0, P_READ },
    [H_APPEAR]     = { 0x2A01, 0, P_READ },
    [H_GATT]       = { 0x2800, 0, P_READ },
    [H_SHELF]      = { 0x2800, 0, P_READ },
    [H_INFO_D]     = { 0x2803, 0, P_READ },
    [H_INFO]       = { 0, GATT_UUID_INFO, P_READ },
    [H_MSG_D]      = { 0x2803, 0, P_READ },
    [H_MSG]        = { 0, GATT_UUID_MESSAGE, P_WRITE | P_WRITE_NR },
    [H_STATUS_D]   = { 0x2803, 0, P_READ },
    [H_STATUS]     = { 0, GATT_UUID_STATUS, P_READ },
    [H_STATUS_CCC] = { 0x2902, 0, P_READ | P_WRITE },
};

static const struct { uint8_t first, last; } services[] = {
    { H_GAP, H_APPEAR }, { H_GATT, H_GATT }, { H_SHELF, H_LAST }
};

static const struct gatt_app *app;
static uint16_t mtu;
static uint8_t  ccc;

static uint8_t  in[4u + GATT_MTU];              /* L2CAP reassembly */
static uint16_t in_len;
static uint8_t  out[4u + GATT_MTU];             /* L2CAP header + PDU being built */

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static uint8_t shelf_uuid(uint8_t *p, uint8_t which)
{
    memcpy(p, gatt_uuid_base, 16);
    p[0] = which;
    return 16u;
}

static uint8_t attr_uuid(uint16_t h, uint8_t *p)
{
    if (attrs[h].uuid16) {
        put16(p, attrs[h].uuid16);
        return 2u;
    }
    return shelf_uuid(p, attrs[h].uuid_shelf);
}

static uint8_t declaration(uint8_t *p, uint8_t props, uint16_t value)
{
    p[0] = props;
    put16(&p[1], value);
    return (uint8_t)(3u + attr_uuid(value, &p[3]));
}

/* An attribute's value; at most 31 bytes. */
static uint8_t attr_value(uint16_t h, uint8_t *p)
{
    switch (h) {
    case H_GAP:      put16(p, 0x1800u); return 2u;
    case H_GATT:     put16(p, 0x1801u); return 2u;
    case H_SHELF:    return shelf_uuid(p, GATT_UUID_SERVICE);
    case H_NAME_D:   return declaration(p, P_READ, H_NAME);
    case H_APPEAR_D: return declaration(p, P_READ, H_APPEAR);
    case H_INFO_D:   return declaration(p, P_READ, H_INFO);
    case H_MSG_D:    return declaration(p, P_WRITE | P_WRITE_NR, H_MSG);
    case H_STATUS_D: return declaration(p, P_READ | P_NOTIFY, H_STATUS);
    case H_NAME: {
        size_t n = strlen(app->name);
        n = n > 28u ? 28u : n;
        memcpy(p, app->name, n);
        return (uint8_t)n;
    }
    case H_APPEAR:     put16(p, 0x0140u); return 2u;        /* generic display */
    case H_INFO:       app->read_info(p); return GATT_INFO_LEN;
    case H_STATUS:     app->read_status(p); return GATT_STATUS_LEN;
    case H_STATUS_CCC: put16(p, ccc); return 2u;
    default:           return 0u;
    }
}

/* ── L2CAP output ───────────────────────────────────────────────────────── */

static uint8_t fragments(uint16_t pdu_len)
{
    return (uint8_t)((pdu_len + 4u + LL_PDU_DATA - 1u) / LL_PDU_DATA);
}

static bool l2cap_send(uint16_t cid, uint16_t len)          /* payload already at &out[4] */
{
    if (ll_tx_space() < fragments(len)) {
        return false;
    }
    put16(&out[0], len);
    put16(&out[2], cid);
    uint16_t total = (uint16_t)(len + 4u);
    for (uint16_t pos = 0; pos < total;) {
        uint16_t left = (uint16_t)(total - pos);
        uint8_t n = (uint8_t)(left > LL_PDU_DATA ? LL_PDU_DATA : left);
        (void)ll_tx_push(pos ? LL_ID_CONT : LL_ID_START, &out[pos], n);
        pos = (uint16_t)(pos + n);
    }
    return true;
}

/* ── ATT ────────────────────────────────────────────────────────────────── */

static uint16_t att_error(uint8_t *r, uint8_t op, uint16_t h, uint8_t err)
{
    r[0] = ATT_ERROR_RSP;
    r[1] = op;
    put16(&r[2], h);
    r[4] = err;
    return 5u;
}

static uint16_t find_info(uint8_t *r, uint16_t h, uint16_t end)
{
    uint16_t n = 2u;
    uint8_t size = 0u;
    for (; h <= end && h <= H_LAST; h++) {
        uint8_t u[16], k = attr_uuid(h, u);
        if (size == 0u) {
            size = k;
        }
        if (k != size || n + 2u + k > mtu) {
            break;
        }
        put16(&r[n], h);
        memcpy(&r[n + 2u], u, k);
        n = (uint16_t)(n + 2u + k);
    }
    r[0] = 0x05u;
    r[1] = size == 2u ? 1u : 2u;
    return n;
}

static uint16_t read_by_type(uint8_t *r, const uint8_t *type, uint8_t tlen, uint16_t h, uint16_t end)
{
    uint16_t n = 2u;
    uint8_t size = 0u;
    for (; h <= end && h <= H_LAST; h++) {
        uint8_t u[16], v[32];
        if (attr_uuid(h, u) != tlen || memcmp(u, type, tlen) != 0 || !(attrs[h].perm & P_READ)) {
            continue;
        }
        uint8_t k = attr_value(h, v);
        if (size == 0u) {
            uint16_t room = (uint16_t)(mtu - 4u);
            k = (uint8_t)(k > room ? room : k);
            size = k;
        }
        if (k != size || n + 2u + k > mtu) {
            break;
        }
        put16(&r[n], h);
        memcpy(&r[n + 2u], v, k);
        n = (uint16_t)(n + 2u + k);
    }
    r[0] = 0x09u;
    r[1] = (uint8_t)(size + 2u);
    return n;
}

static uint16_t read_groups(uint8_t *r, uint16_t h, uint16_t end)
{
    uint16_t n = 2u;
    uint8_t size = 0u;
    for (uint8_t i = 0; i < sizeof(services) / sizeof(services[0]); i++) {
        if (services[i].first < h || services[i].first > end) {
            continue;
        }
        uint8_t v[16], k = attr_value(services[i].first, v);
        if (size == 0u) {
            size = k;
        }
        if (k != size || n + 4u + k > mtu) {
            break;
        }
        put16(&r[n], services[i].first);
        put16(&r[n + 2u], services[i].last);
        memcpy(&r[n + 4u], v, k);
        n = (uint16_t)(n + 4u + k);
    }
    r[0] = 0x11u;
    r[1] = (uint8_t)(size + 4u);
    return n;
}

static uint16_t find_by_value(uint8_t *r, uint16_t h, uint16_t end, uint16_t type,
                              const uint8_t *val, uint16_t vlen)
{
    uint16_t n = 1u;
    r[0] = 0x07u;
    if (type != 0x2800u) {
        return n;
    }
    for (uint8_t i = 0; i < sizeof(services) / sizeof(services[0]); i++) {
        uint8_t v[16];
        if (services[i].first < h || services[i].first > end || n + 4u > mtu
            || attr_value(services[i].first, v) != vlen || memcmp(v, val, vlen) != 0) {
            continue;
        }
        put16(&r[n], services[i].first);
        put16(&r[n + 2u], services[i].last);
        n = (uint16_t)(n + 4u);
    }
    return n;
}

static uint8_t do_write(uint16_t h, const uint8_t *d, uint16_t len, uint8_t need)
{
    if (h == 0u || h > H_LAST) {
        return ERR_INVALID_HANDLE;
    }
    if (!(attrs[h].perm & need)) {
        return ERR_WRITE_NOT_PERM;
    }
    if (h == H_STATUS_CCC) {
        if (len != 2u) {
            return ERR_BAD_LENGTH;
        }
        ccc = d[0] & 1u;
        return 0u;
    }
    if (len == 0u || len > GATT_MSG_MAX) {
        return ERR_BAD_LENGTH;
    }
    app->message(d, (uint8_t)len);
    return 0u;
}

/* Returns the response length at r, 0 for none. */
static uint16_t att_request(const uint8_t *q, uint16_t len, uint8_t *r)
{
    uint8_t  op = q[0];
    uint16_t h  = len >= 3u ? le16(&q[1]) : 0u;
    uint16_t end = len >= 5u ? le16(&q[3]) : 0u;
    uint16_t n;

    switch (op) {
    case 0x02:                                              /* exchange MTU */
        if (len != 3u) {
            return att_error(r, op, 0u, ERR_INVALID_PDU);
        }
        mtu = h < 23u ? 23u : (h > GATT_MTU ? GATT_MTU : h);
        r[0] = 0x03u;
        put16(&r[1], GATT_MTU);
        return 3u;

    case 0x04:                                              /* find information */
    case 0x06:                                              /* find by type value */
    case 0x08:                                              /* read by type */
    case 0x10:                                              /* read by group type */
        if (len < (op == 0x04u ? 5u : 7u)) {
            return att_error(r, op, 0u, ERR_INVALID_PDU);
        }
        if (h == 0u || h > end) {
            return att_error(r, op, h, ERR_INVALID_HANDLE);
        }
        if (op == 0x04u) {
            n = find_info(r, h, end);
        } else if (op == 0x06u) {
            n = (uint16_t)(find_by_value(r, h, end, le16(&q[5]), &q[7], (uint16_t)(len - 7u)) + 1u);
            return n > 2u ? (uint16_t)(n - 1u) : att_error(r, op, h, ERR_NOT_FOUND);
        } else if (len != 7u && len != 21u) {
            return att_error(r, op, h, ERR_INVALID_PDU);
        } else if (op == 0x08u) {
            n = read_by_type(r, &q[5], (uint8_t)(len - 5u), h, end);
        } else {
            if (len != 7u || le16(&q[5]) != 0x2800u) {
                return att_error(r, op, h, ERR_GROUP_TYPE);
            }
            n = read_groups(r, h, end);
        }
        return n > 2u ? n : att_error(r, op, h, ERR_NOT_FOUND);

    case 0x0A:                                              /* read */
    case 0x0C: {                                            /* read blob */
        uint8_t v[32];
        uint16_t off = 0u;
        if (len != (op == 0x0Au ? 3u : 5u)) {
            return att_error(r, op, h, ERR_INVALID_PDU);
        }
        if (h == 0u || h > H_LAST) {
            return att_error(r, op, h, ERR_INVALID_HANDLE);
        }
        if (!(attrs[h].perm & P_READ)) {
            return att_error(r, op, h, ERR_READ_NOT_PERM);
        }
        n = attr_value(h, v);
        if (op == 0x0Cu) {
            off = end;
            if (off > n) {
                return att_error(r, op, h, ERR_INVALID_OFFSET);
            }
        }
        n = (uint16_t)(n - off);
        n = n > mtu - 1u ? (uint16_t)(mtu - 1u) : n;
        r[0] = (uint8_t)(op + 1u);
        memcpy(&r[1], &v[off], n);
        return (uint16_t)(n + 1u);
    }

    case 0x12: {                                            /* write request */
        if (len < 3u) {
            return att_error(r, op, 0u, ERR_INVALID_PDU);
        }
        uint8_t e = do_write(h, &q[3], (uint16_t)(len - 3u), P_WRITE);
        if (e) {
            return att_error(r, op, h, e);
        }
        r[0] = 0x13u;
        return 1u;
    }

    case 0x52:                                              /* write command */
        if (len >= 3u) {
            (void)do_write(h, &q[3], (uint16_t)(len - 3u), P_WRITE_NR);
        }
        return 0u;

    case 0x1E:                                              /* handle value confirmation */
        return 0u;

    default:
        /* commands (bit 6) get no answer, nor do responses, which are odd */
        return (op & 0x41u) ? 0u : att_error(r, op, 0u, ERR_NOT_SUPPORTED);
    }
}

static void handle_pdu(void)
{
    uint16_t len = le16(&in[0]), cid = le16(&in[2]);
    const uint8_t *q = &in[4];
    uint8_t *r = &out[4];
    uint16_t n = 0u;

    if (len == 0u) {
        return;
    }
    if (cid == CID_ATT) {
        n = att_request(q, len, r);
    } else if (cid == CID_SMP) {
        if (q[0] != 0x05u) {                                /* pairing failed: not supported */
            r[0] = 0x05u;
            r[1] = 0x05u;
            n = 2u;
        }
    } else if (cid == CID_SIGNAL && len >= 4u && q[0] != 0x01u && (q[0] & 1u) == 0u) {
        r[0] = 0x01u;                                       /* command reject: not understood */
        r[1] = q[1];
        put16(&r[2], 2u);
        put16(&r[4], 0u);
        n = 6u;
    }
    if (n) {
        (void)l2cap_send(cid, n);
    }
}

/* ── public ─────────────────────────────────────────────────────────────── */

void gatt_reset(const struct gatt_app *a)
{
    app    = a;
    mtu    = 23u;
    ccc    = 0u;
    in_len = 0u;
}

bool gatt_poll(void)
{
    struct ll_pdu p;

    /* The answer must always fit, so start nothing until the last one is on its way. */
    while (ll_tx_space() >= fragments(GATT_MTU) && ll_rx_pop(&p)) {
        if (p.llid == LL_ID_START) {
            in_len = 0u;
        } else if (in_len == 0u) {
            continue;                                       /* tail of something we dropped */
        }
        if (in_len + p.len > sizeof(in)) {
            in_len = 0u;
            continue;
        }
        memcpy(&in[in_len], p.data, p.len);
        in_len = (uint16_t)(in_len + p.len);
        if (in_len >= 4u && in_len >= 4u + le16(in)) {
            in_len = 0u;
            handle_pdu();
            return true;
        }
    }
    return false;
}

bool gatt_subscribed(void)
{
    return ccc != 0u;
}

bool gatt_notify_status(void)
{
    if (!ccc) {
        return false;
    }
    out[4] = 0x1Bu;
    put16(&out[5], H_STATUS);
    app->read_status(&out[7]);
    return l2cap_send(CID_ATT, 3u + GATT_STATUS_LEN);
}
