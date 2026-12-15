/**
 * @file main.c
 * @brief ShelfKit USB power analyzer firmware (WCH CH552T + TI INA219)
 *
 * Streams timestamped CSV samples over USB CDC-ACM, tracks integrated charge (uAs)
 * and average/min/max current on-chip, reads two high-Z digital marker pins (D0/D1)
 * alongside every sample for correlating firmware events, and accepts runtime config
 * commands for arbitrary shunt resistors, PGA gain, ADC resolution/averaging, and
 * button-less entry into the WCH ROM USB bootloader.
 */

#include <stdint.h>
#include "ch552.h"
#include "board_config.h"
#include "timebase.h"
#include "usb_cdc.h"
#include "i2c_sw.h"
#include "ina219.h"
#include "shelfver.h"

/* ── Compact ASCII formatting helpers (no printf_large bloat) ─────────── */

static void put_crlf(void)
{
    usb_cdc_putc('\r');
    usb_cdc_putc('\n');
}

static void put_u32(uint32_t v)
{
    char __xdata buf[10];
    uint8_t n = 0;

    if (v == 0) {
        usb_cdc_putc('0');
        return;
    }
    while (v > 0) {
        buf[n++] = (char)('0' + (v % 10UL));
        v /= 10UL;
    }
    while (n > 0) {
        usb_cdc_putc((uint8_t)buf[--n]);
    }
}

static void put_i32(int32_t v)
{
    if (v < 0) {
        usb_cdc_putc('-');
        /* Handle INT32_MIN safely via unsigned negation */
        put_u32((uint32_t)(0UL - (uint32_t)v));
    } else {
        put_u32((uint32_t)v);
    }
}

static void put_u16_pad3(uint16_t v)
{
    usb_cdc_putc((uint8_t)('0' + (v / 100u) % 10u));
    usb_cdc_putc((uint8_t)('0' + (v / 10u) % 10u));
    usb_cdc_putc((uint8_t)('0' + (v % 10u)));
}

static void put_hex2(uint8_t v)
{
    static const __code char hex[] = "0123456789ABCDEF";
    usb_cdc_putc((uint8_t)hex[v >> 4]);
    usb_cdc_putc((uint8_t)hex[v & 0x0Fu]);
}

/* ── Application state ────────────────────────────────────────────────── */

static ina219_cfg_t __xdata g_cfg;
static uint8_t __xdata g_ina_ok = 0;

static uint8_t  __xdata g_streaming = 0;
static uint16_t __xdata g_period_ms = DEFAULT_STREAM_PERIOD_MS;
static uint32_t __xdata g_last_sample_ms = 0;

/* Running charge & statistics integrator */
typedef struct {
    uint32_t samples;
    uint32_t elapsed_ms;
    uint16_t elapsed_us_rem;    /* fractional microseconds carried into elapsed_ms */
    int32_t  charge_uas;        /* integrated charge in microamp-seconds (uC) */
    int32_t  charge_nas;        /* fractional remainder in nanoamp-seconds (-999..999) */
    int32_t  min_ua;
    int32_t  max_ua;
    uint16_t min_vbus_mv;
    uint16_t ovf_count;
    uint8_t  has_prev;
    timestamp_t prev_ts;
} accum_t;

static accum_t __xdata g_acc;
static timestamp_t __xdata g_ts;
static ina219_sample_t __xdata g_sample;
static uint16_t __xdata g_bus_raw;

static void accum_reset(void)
{
    g_acc.samples = 0;
    g_acc.elapsed_ms = 0;
    g_acc.elapsed_us_rem = 0;
    g_acc.charge_uas = 0;
    g_acc.charge_nas = 0;
    g_acc.min_ua = 2147483647L;
    g_acc.max_ua = -2147483647L - 1L;
    g_acc.min_vbus_mv = 0xFFFFu;
    g_acc.ovf_count = 0;
    g_acc.has_prev = 0;
}

static void accum_update(const timestamp_t __xdata *ts, const ina219_sample_t __xdata *s)
{
    g_acc.samples++;
    if (s->current_ua < g_acc.min_ua) { g_acc.min_ua = s->current_ua; }
    if (s->current_ua > g_acc.max_ua) { g_acc.max_ua = s->current_ua; }
    if (s->vbus_mv < g_acc.min_vbus_mv) { g_acc.min_vbus_mv = s->vbus_mv; }
    if (s->ovf) { g_acc.ovf_count++; }

    if (g_acc.has_prev) {
        static int32_t __xdata dms;
        static int32_t __xdata dus;
        dms = (int32_t)(ts->ms - g_acc.prev_ts.ms);
        dus = (int32_t)ts->us - (int32_t)g_acc.prev_ts.us;
        if (dus < 0) {
            dms--;
            dus += 1000L;
        }
        /* Ignore absurd gaps (> 60 s) so a stopped-then-restarted stream doesn't skew uAs */
        if (dms >= 0 && dms < 60000L) {
            static int32_t __xdata i_ma;
            static int32_t __xdata i_rem;
            static int32_t __xdata add_uas;
            static int32_t __xdata add_nas;

            i_ma = s->current_ua / 1000L;
            i_rem = s->current_ua % 1000L;

            g_acc.elapsed_ms += (uint32_t)dms;
            g_acc.elapsed_us_rem += (uint16_t)dus;
            if (g_acc.elapsed_us_rem >= 1000u) {
                g_acc.elapsed_us_rem -= 1000u;
                g_acc.elapsed_ms++;
            }

            /* Exact integration without 64-bit math:
             *   uAs += (i_ua / 1000) * dt_ms
             *   nAs += (i_ua % 1000) * dt_ms + (i_ua * dt_us) / 1000 */
            add_uas = i_ma * dms;
            add_nas = i_rem * dms + i_ma * dus + (i_rem * dus) / 1000L;

            g_acc.charge_uas += add_uas + (add_nas / 1000L);
            g_acc.charge_nas += (add_nas % 1000L);
            if (g_acc.charge_nas >= 1000L) {
                g_acc.charge_uas += 1L;
                g_acc.charge_nas -= 1000L;
            } else if (g_acc.charge_nas <= -1000L) {
                g_acc.charge_uas -= 1L;
                g_acc.charge_nas += 1000L;
            }
        }
    }

    g_acc.prev_ts.ms = ts->ms;
    g_acc.prev_ts.us = ts->us;
    g_acc.has_prev = 1;
}

static uint8_t read_markers(void)
{
    uint8_t m = 0;
    if (MARKER_D0_PIN) { m |= 0x01u; }
    if (MARKER_D1_PIN) { m |= 0x02u; }
    return m;
}

/* ── Output printers ──────────────────────────────────────────────────── */

static void print_csv_header(void)
{
    usb_cdc_puts("# t_ms,vbus_mv,vshunt_10uv,i_ua,p_uw,pins,ovf\r\n");
    usb_cdc_flush();
}

static void emit_sample(const timestamp_t __xdata *ts, const ina219_sample_t __xdata *s, uint8_t pins)
{
    put_u32(ts->ms);
    usb_cdc_putc('.');
    put_u16_pad3(ts->us);
    usb_cdc_putc(',');
    put_u32(s->vbus_mv);
    usb_cdc_putc(',');
    put_i32(s->vshunt_10uv);
    usb_cdc_putc(',');
    put_i32(s->current_ua);
    usb_cdc_putc(',');
    put_i32(s->power_uw);
    usb_cdc_putc(',');
    usb_cdc_putc((uint8_t)('0' + pins));
    usb_cdc_putc(',');
    usb_cdc_putc(s->ovf ? '1' : '0');
    put_crlf();
}

static void print_summary(void)
{
    static int32_t __xdata avg_ua;
    avg_ua = 0;

    if (g_acc.elapsed_ms > 0) {
        static int32_t __xdata q;
        static int32_t __xdata r;
        q = g_acc.charge_uas / (int32_t)g_acc.elapsed_ms;
        r = g_acc.charge_uas % (int32_t)g_acc.elapsed_ms;
        avg_ua = q * 1000L + (r * 1000L + g_acc.charge_nas) / (int32_t)g_acc.elapsed_ms;
    }

    usb_cdc_puts("# summary ms=");
    put_u32(g_acc.elapsed_ms);
    usb_cdc_puts(" n=");
    put_u32(g_acc.samples);
    usb_cdc_puts(" avg_ua=");
    put_i32(avg_ua);
    usb_cdc_puts(" min_ua=");
    put_i32(g_acc.samples ? g_acc.min_ua : 0L);
    usb_cdc_puts(" max_ua=");
    put_i32(g_acc.samples ? g_acc.max_ua : 0L);
    usb_cdc_puts(" uAs=");
    put_i32(g_acc.charge_uas);
    usb_cdc_puts(" min_vbus_mv=");
    put_u32(g_acc.samples ? g_acc.min_vbus_mv : 0u);
    usb_cdc_puts(" ovf=");
    put_u32(g_acc.ovf_count);
    put_crlf();
    usb_cdc_flush();
}

static void print_info(void)
{
    static const __code uint16_t pga_mv[4] = { 40u, 80u, 160u, 320u };

    usb_cdc_puts("# ShelfKit Hubble Power Meter fw=");
    put_u32(shelf_fw_info[SHELF_FW_INFO_MAJOR]);
    usb_cdc_putc('.');
    put_u32(shelf_fw_info[SHELF_FW_INFO_MINOR]);
    usb_cdc_putc('.');
    put_u32(shelf_fw_info[SHELF_FW_INFO_PATCH]);
    usb_cdc_putc('-');
    put_u32((uint16_t)shelf_fw_info[SHELF_FW_INFO_BLO]
            | ((uint16_t)shelf_fw_info[SHELF_FW_INFO_BHI] << 8));
    usb_cdc_puts(" chip=0x");
    put_hex2(CHIP_ID);
    usb_cdc_puts(" ina219=");
    usb_cdc_puts(g_ina_ok ? "ok" : "MISSING");
    usb_cdc_puts(" addr=0x");
    put_hex2(g_cfg.addr);
    put_crlf();

    usb_cdc_puts("# cfg shunt_mohm=");
    put_u32(g_cfg.shunt_mohm);
    usb_cdc_puts(" ofs_10uv=");
    put_i32(g_cfg.shunt_offset);
    usb_cdc_puts(" pga=+/-");
    put_u32(pga_mv[g_cfg.pga & 3u]);
    usb_cdc_puts("mV adc=");
    put_u32(g_cfg.adc);
    usb_cdc_puts(" brng=");
    put_u32(g_cfg.brng ? 32u : 16u);
    usb_cdc_puts("V mode=");
    usb_cdc_puts(g_cfg.shunt_only ? "shunt" : "shunt+bus");
    usb_cdc_puts(" stream=");
    if (g_streaming) {
        put_u32(g_period_ms);
        usb_cdc_puts("ms");
    } else {
        usb_cdc_puts("off");
    }
    usb_cdc_puts(" tx_drop=");
    put_u32(usb_cdc_tx_dropped());
    put_crlf();
    usb_cdc_flush();
}

static void print_help(void)
{
    usb_cdc_puts("# Commands:\r\n");
    usb_cdc_puts("#   I           status & config\r\n");
    usb_cdc_puts("#   1           single sample\r\n");
    usb_cdc_puts("#   S [ms]      stream CSV (S 0 = every INA219 conversion)\r\n");
    usb_cdc_puts("#   X           stop streaming + print summary\r\n");
    usb_cdc_puts("#   A / Z       print summary / zero integrator\r\n");
    usb_cdc_puts("#   R <mohm>    shunt resistance in mOhm (100=0.1R, 1000=1R)\r\n");
    usb_cdc_puts("#   G <0..3>    PGA: 0=40mV 1=80mV 2=160mV 3=320mV\r\n");
    usb_cdc_puts("#   N <0..15>   ADC: 0=9b..3=12b, 9=2x..15=128x avg\r\n");
    usb_cdc_puts("#   V <16|32>   bus voltage range (V)\r\n");
    usb_cdc_puts("#   M <0|1>     0=shunt+bus, 1=shunt-only fast\r\n");
    usb_cdc_puts("#   C <addr>    INA219 I2C addr (0x40..0x4F)\r\n");
    usb_cdc_puts("#   P <preset>  fast | normal | sleep\r\n");
    usb_cdc_puts("#   TARE [0]    zero-offset calibration (open load; TARE 0 clears)\r\n");
    usb_cdc_puts("#   SCAN        scan I2C bus\r\n");
    usb_cdc_puts("#   BOOT        enter CH552 USB ROM bootloader\r\n");
    usb_cdc_flush();
}

static void do_i2c_scan(void)
{
    uint8_t addr;
    uint8_t found = 0;

    usb_cdc_puts("# i2c scan:");
    for (addr = 0x08u; addr <= 0x77u; addr++) {
        if (i2c_probe(addr)) {
            usb_cdc_puts(" 0x");
            put_hex2(addr);
            found++;
        }
    }
    if (!found) {
        usb_cdc_puts(" (none)");
    }
    put_crlf();
    usb_cdc_flush();
}

static void jump_bootloader(void)
{
    typedef void (*boot_fn_t)(void);

    usb_cdc_puts("# entering CH552 USB bootloader...\r\n");
    usb_cdc_flush();
    delay_ms(50);

    EA = 0;
    TR2 = 0;
    ET2 = 0;
    usb_cdc_detach();
    delay_us(20000u);

    ((boot_fn_t)BOOT_LOAD_ADDR)();
}

/* ── Command parser ───────────────────────────────────────────────────── */

#define CMD_BUF_LEN 48u
static char __xdata g_cmd[CMD_BUF_LEN];
static uint8_t __xdata g_cmd_len = 0;

static char to_upper(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static const __xdata char *skip_ws(const __xdata char *p)
{
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    return p;
}

static uint8_t parse_u32(const __xdata char *p, uint32_t __xdata *out)
{
    static uint32_t __xdata v;
    uint8_t any = 0;
    v = 0;

    p = skip_ws(p);
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
        while (1) {
            char c = to_upper(*p);
            if (c >= '0' && c <= '9') {
                v = (v << 4) | (uint32_t)(c - '0');
            } else if (c >= 'A' && c <= 'F') {
                v = (v << 4) | (uint32_t)(c - 'A' + 10);
            } else {
                break;
            }
            any = 1;
            p++;
        }
    } else {
        while (*p >= '0' && *p <= '9') {
            v = v * 10UL + (uint32_t)(*p - '0');
            any = 1;
            p++;
        }
    }
    if (any) {
        *out = v;
    }
    return any;
}

static uint8_t word_eq(const __xdata char *s, const __code char *lit)
{
    while (*lit) {
        if (to_upper(*s) != to_upper(*lit)) {
            return 0;
        }
        s++;
        lit++;
    }
    return (*s == '\0' || *s == ' ' || *s == '\t');
}

static void do_tare(const __xdata char *arg)
{
    static int32_t __xdata sum;
    static uint16_t __xdata raw;
    static uint32_t __xdata val;
    uint8_t i;

    if (parse_u32(arg, &val) && val == 0UL) {
        g_cfg.shunt_offset = 0;
        usb_cdc_puts("# ok: offset cleared\r\n");
        usb_cdc_flush();
        return;
    }
    if (!g_ina_ok) {
        g_ina_ok = ina219_apply(&g_cfg);
    }
    if (!g_ina_ok) {
        usb_cdc_puts("# err: INA219 missing\r\n");
        usb_cdc_flush();
        return;
    }

    sum = 0;
    for (i = 0; i < 16u; i++) {
        delay_ms(2);
        if (!ina219_read_reg(g_cfg.addr, INA219_REG_SHUNT, &raw)) {
            usb_cdc_puts("# err: I2C read failed\r\n");
            usb_cdc_flush();
            return;
        }
        sum += (int16_t)raw;
    }
    g_cfg.shunt_offset = (int16_t)((sum >= 0 ? (sum + 8L) : (sum - 8L)) / 16L);
    usb_cdc_puts("# ok: tare ofs_10uv=");
    put_i32(g_cfg.shunt_offset);
    put_crlf();
    usb_cdc_flush();
}

static void apply_ina_and_report(void)
{
    g_ina_ok = ina219_apply(&g_cfg);
    if (!g_ina_ok) {
        usb_cdc_puts("# err: INA219 not responding at 0x");
        put_hex2(g_cfg.addr);
        put_crlf();
        usb_cdc_flush();
    } else {
        print_info();
    }
}

static void handle_command(const __xdata char *line)
{
    const __xdata char *p = skip_ws(line);
    char c0;
    static uint32_t __xdata val;

    if (*p == '\0') {
        return;
    }

    /* Multi-letter commands first */
    if (word_eq(p, "SCAN")) {
        do_i2c_scan();
        return;
    }
    if (word_eq(p, "TARE")) {
        do_tare(skip_ws(p + 4));
        return;
    }
    if (word_eq(p, "BOOT")) {
        jump_bootloader();
        return;
    }

    c0 = to_upper(*p);
    p = skip_ws(p + 1);

    switch (c0) {
    case 'H':
    case '?':
        print_help();
        break;

    case 'I':
        print_info();
        break;

    case '1':
        if (!g_ina_ok) {
            g_ina_ok = ina219_apply(&g_cfg);
        }
        if (!g_ina_ok) {
            usb_cdc_puts("# err: INA219 missing\r\n");
            usb_cdc_flush();
        } else {
            uint8_t pins = read_markers();
            timebase_now(&g_ts);
            if (ina219_read_sample(&g_cfg, &g_sample, 0, 0)) {
                accum_update(&g_ts, &g_sample);
                emit_sample(&g_ts, &g_sample, pins);
                usb_cdc_flush();
            } else {
                g_ina_ok = 0;
                usb_cdc_puts("# err: I2C read failed\r\n");
                usb_cdc_flush();
            }
        }
        break;

    case 'S':
        if (parse_u32(p, &val)) {
            g_period_ms = (val > 60000UL) ? 60000u : (uint16_t)val;
        }
        if (!g_ina_ok) {
            g_ina_ok = ina219_apply(&g_cfg);
        }
        if (!g_ina_ok) {
            usb_cdc_puts("# err: INA219 missing\r\n");
            usb_cdc_flush();
            break;
        }
        ina219_clear_cnvr(&g_cfg);
        g_streaming = 1;
        g_last_sample_ms = millis();
        print_csv_header();
        break;

    case 'X':
        g_streaming = 0;
        print_summary();
        break;

    case 'A':
        print_summary();
        break;

    case 'Z':
        accum_reset();
        usb_cdc_puts("# ok: integrator reset\r\n");
        usb_cdc_flush();
        break;

    case 'R':
        if (parse_u32(p, &val) && val >= 1UL && val <= 1000000UL) {
            g_cfg.shunt_mohm = val;
            print_info();
        } else {
            usb_cdc_puts("# err: R <1..1000000> (mOhm)\r\n");
            usb_cdc_flush();
        }
        break;

    case 'G':
        if (parse_u32(p, &val) && val <= 3UL) {
            g_cfg.pga = (uint8_t)val;
            apply_ina_and_report();
        } else {
            usb_cdc_puts("# err: G <0..3>\r\n");
            usb_cdc_flush();
        }
        break;

    case 'N':
        if (parse_u32(p, &val) && val <= 15UL) {
            g_cfg.adc = (uint8_t)val;
            apply_ina_and_report();
        } else {
            usb_cdc_puts("# err: N <0..15>\r\n");
            usb_cdc_flush();
        }
        break;

    case 'V':
        if (parse_u32(p, &val) && (val == 16UL || val == 32UL)) {
            g_cfg.brng = (val == 32UL) ? INA219_BRNG_32V : INA219_BRNG_16V;
            apply_ina_and_report();
        } else {
            usb_cdc_puts("# err: V <16|32>\r\n");
            usb_cdc_flush();
        }
        break;

    case 'M':
        if (parse_u32(p, &val) && val <= 1UL) {
            g_cfg.shunt_only = (uint8_t)val;
            apply_ina_and_report();
        } else {
            usb_cdc_puts("# err: M <0|1>\r\n");
            usb_cdc_flush();
        }
        break;

    case 'C':
        if (parse_u32(p, &val) && val >= 0x40UL && val <= 0x4FUL) {
            g_cfg.addr = (uint8_t)val;
            apply_ina_and_report();
        } else {
            usb_cdc_puts("# err: C <0x40..0x4F>\r\n");
            usb_cdc_flush();
        }
        break;

    case 'P':
        if (word_eq(p, "FAST")) {
            g_cfg.brng = INA219_BRNG_16V;
            g_cfg.pga = INA219_PGA_320MV;
            g_cfg.adc = INA219_ADC_10BIT;
            g_cfg.shunt_only = 0;
            g_period_ms = 0;
            apply_ina_and_report();
        } else if (word_eq(p, "NORMAL")) {
            g_cfg.brng = INA219_BRNG_16V;
            g_cfg.pga = INA219_PGA_320MV;
            g_cfg.adc = INA219_ADC_12BIT;
            g_cfg.shunt_only = 0;
            g_period_ms = 10;
            apply_ina_and_report();
        } else if (word_eq(p, "SLEEP")) {
            g_cfg.brng = INA219_BRNG_16V;
            g_cfg.pga = INA219_PGA_40MV;
            g_cfg.adc = INA219_ADC_AVG64;
            g_cfg.shunt_only = 0;
            g_period_ms = 100;
            apply_ina_and_report();
        } else {
            usb_cdc_puts("# err: P <fast|normal|sleep>\r\n");
            usb_cdc_flush();
        }
        break;

    default:
        usb_cdc_puts("# err: unknown cmd (try H)\r\n");
        usb_cdc_flush();
        break;
    }
}

static void poll_commands(void)
{
    int16_t ch;
    while ((ch = usb_cdc_getc()) >= 0) {
        char c = (char)ch;
        if (c == '\r' || c == '\n') {
            if (g_cmd_len > 0) {
                g_cmd[g_cmd_len] = '\0';
                handle_command(g_cmd);
                g_cmd_len = 0;
            }
        } else if (c == 0x08 || c == 0x7F) {
            if (g_cmd_len > 0) {
                g_cmd_len--;
            }
        } else if (g_cmd_len < (CMD_BUF_LEN - 1u)) {
            g_cmd[g_cmd_len++] = c;
        }
    }
}

/* ── Hardware init and main loop ──────────────────────────────────────── */

static void gpio_init(void)
{
    /* Digital marker inputs D0/D1: high-Z floating inputs (no pull-up current into DUT!) */
    P1_MOD_OC &= (uint8_t)~(MARKER_D0_BIT | MARKER_D1_BIT);
    P1_DIR_PU &= (uint8_t)~(MARKER_D0_BIT | MARKER_D1_BIT);

    /* Status LED: push-pull output */
    P3_MOD_OC &= (uint8_t)~LED_BIT;
    P3_DIR_PU |= LED_BIT;
    LED_OFF();
}

static void update_led(uint32_t now_ms)
{
    if (g_streaming) {
        LED_ON();
    } else if (g_ina_ok) {
        /* 1 Hz idle heartbeat (100 ms pulse every 1000 ms) */
        if ((now_ms % 1000UL) < 100UL) {
            LED_ON();
        } else {
            LED_OFF();
        }
    } else {
        /* Fast 5 Hz blink when INA219 is missing */
        if ((now_ms % 200UL) < 100UL) {
            LED_ON();
        } else {
            LED_OFF();
        }
    }
}

void main(void)
{
    uint8_t prev_dtr = 0;

    timebase_init();
    gpio_init();
    i2c_init();
    usb_cdc_init();
    EA = 1;

    /* Default INA219 setup: 16 V range, +/-320 mV PGA (+/-32 mA headroom on 10R shunt,
     * still 1.0 uA/LSB resolution), 12-bit 532 us conversions, shunt+bus continuous */
    g_cfg.addr = INA219_DEFAULT_ADDR;
    g_cfg.brng = INA219_BRNG_16V;
    g_cfg.pga = INA219_PGA_320MV;
    g_cfg.adc = INA219_ADC_12BIT;
    g_cfg.shunt_only = 0;
    g_cfg.shunt_mohm = INA219_DEFAULT_SHUNT_MOHM;
    g_cfg.shunt_offset = 0;

    accum_reset();
    g_ina_ok = ina219_apply(&g_cfg);

    while (1) {
        uint32_t now_ms = millis();
        uint8_t dtr = usb_cdc_dtr();

        /* Print banner automatically when a host terminal opens the COM port */
        if (dtr && !prev_dtr) {
            delay_ms(20);
            print_info();
        } else if (!dtr && prev_dtr) {
            /* Stop streaming when host disconnects so reconnect starts cleanly */
            g_streaming = 0;
        }
        prev_dtr = dtr;

        poll_commands();

        if (g_streaming && g_ina_ok) {
            uint8_t take = 0;
            uint8_t have_bus = 0;
            g_bus_raw = 0;

            if (g_period_ms == 0) {
                /* Stream on every fresh INA219 conversion (CNVR flag) */
                if (ina219_check_ready(&g_cfg, &g_bus_raw)) {
                    take = 1;
                    have_bus = 1;
                }
            } else if ((uint32_t)(now_ms - g_last_sample_ms) >= (uint32_t)g_period_ms) {
                g_last_sample_ms += g_period_ms;
                /* Catch up if host stalled > 4 periods */
                if ((uint32_t)(now_ms - g_last_sample_ms) > ((uint32_t)g_period_ms << 2)) {
                    g_last_sample_ms = now_ms;
                }
                take = 1;
            }

            if (take) {
                uint8_t pins = read_markers();

                timebase_now(&g_ts);
                if (ina219_read_sample(&g_cfg, &g_sample, have_bus, g_bus_raw)) {
                    if (g_period_ms == 0) {
                        ina219_clear_cnvr(&g_cfg);
                    }
                    accum_update(&g_ts, &g_sample);
                    emit_sample(&g_ts, &g_sample, pins);
                } else {
                    g_ina_ok = 0;
                    g_streaming = 0;
                    usb_cdc_puts("# err: I2C read failed, stream stopped\r\n");
                    usb_cdc_flush();
                }
            }
        }

        update_led(now_ms);
    }
}
