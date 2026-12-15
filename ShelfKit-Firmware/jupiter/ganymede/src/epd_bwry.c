/**
 * @file epd_bwry.c
 * @brief Pervasive Displays E2741QS0B3 7.4" BWRY Medium e-paper driver (Ganymede)
 *
 * Uses bit-banged 3-wire SPI on PC00/PC01 for the ~120-byte OTP read (once per boot),
 * then hardware USART0 SPI at ~4.8 MHz for fast command/framebuffer writes.
 *
 * Sequence from Pervasive Displays "BWRY Medium update procedure" and bench-verified
 * on RFRTx026D hardware.
 */

#include "epd_bwry.h"
#include "efr32fg22.h"
#include "board.h"
#include "hal.h"

#define EPD_CHIP_ID_EXPECTED    0x0D04u
#define EPD_OTP_CHECK_CODE      0xA5u
#define EPD_OTP_BANK1_OFFSET    0x70u

static uint8_t  otp_buf[EPD_OTP_SIZE];
static bool     otp_cached = false;
static uint8_t  otp_bank_cached = 0xFFu;
static uint16_t chip_id_cached = 0u;
static bool     hw_spi_active = false;

static inline void cs_lo(void)  { gpio_clr(BOARD_EPD_PORT, BOARD_EPD_CS_PIN); }
static inline void cs_hi(void)  { gpio_set(BOARD_EPD_PORT, BOARD_EPD_CS_PIN); }
static inline void dc_cmd(void) { gpio_clr(BOARD_EPD_PORT, BOARD_EPD_DC_PIN); }
static inline void dc_dat(void) { gpio_set(BOARD_EPD_PORT, BOARD_EPD_DC_PIN); }
static inline void rst_lo(void) { gpio_clr(BOARD_EPD_PORT, BOARD_EPD_RST_PIN); }
static inline void rst_hi(void) { gpio_set(BOARD_EPD_PORT, BOARD_EPD_RST_PIN); }
static inline uint8_t busy_is_ready(void) { return gpio_get(BOARD_EPD_BUSY_PORT, BOARD_EPD_BUSY_PIN); }

static bool wait_busy(uint32_t limit_ms, uint32_t *elapsed_out)
{
    for (uint32_t ms = 0; ms < limit_ms; ms++) {
        if (busy_is_ready()) {
            if (elapsed_out) {
                *elapsed_out = ms;
            }
            return true;
        }
        delay_ms(1);
    }
    if (elapsed_out) {
        *elapsed_out = limit_ms;
    }
    return false;
}

/* ── Bit-banged 3-wire SPI (for Chip ID and OTP reads, ~500 kHz) ────────── */
static void bb_enable(void)
{
    if (hw_spi_active) {
        USART0->CMD = USART_CMD_TXDIS | USART_CMD_RXDIS;
        GPIO_USARTROUTE(0)->ROUTEEN = 0u;
        USART0->EN = 0u;
        CMU->CLKEN0 &= ~CMU_CLKEN0_USART0;
        hw_spi_active = false;
    }
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_SDA_PIN, GPIO_MODE_PUSHPULL, 0);
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_SCK_PIN, GPIO_MODE_PUSHPULL, 0);
}

static void bb_write_byte(uint8_t b)
{
    for (uint8_t i = 0; i < 8u; i++) {
        if (b & 0x80u) gpio_set(BOARD_EPD_PORT, BOARD_EPD_SDA_PIN);
        else           gpio_clr(BOARD_EPD_PORT, BOARD_EPD_SDA_PIN);
        delay_us(1);
        gpio_set(BOARD_EPD_PORT, BOARD_EPD_SCK_PIN);
        delay_us(1);
        gpio_clr(BOARD_EPD_PORT, BOARD_EPD_SCK_PIN);
        b <<= 1;
    }
}

static void bb_cmd(uint8_t cmd)
{
    dc_cmd();
    cs_lo();
    bb_write_byte(cmd);
    cs_hi();
    dc_dat();
}

static void bb_data_framed(uint8_t val)
{
    dc_dat();
    cs_lo();
    bb_write_byte(val);
    cs_hi();
}

static uint8_t bb_read_framed(void)
{
    uint8_t val = 0u;
    dc_dat();
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_SDA_PIN, GPIO_MODE_INPUT, 0);
    cs_lo();
    delay_us(1);
    for (uint8_t i = 0; i < 8u; i++) {
        val <<= 1;
        gpio_set(BOARD_EPD_PORT, BOARD_EPD_SCK_PIN);
        delay_us(1);
        if (gpio_get(BOARD_EPD_PORT, BOARD_EPD_SDA_PIN)) {
            val |= 1u;
        }
        gpio_clr(BOARD_EPD_PORT, BOARD_EPD_SCK_PIN);
        delay_us(1);
    }
    cs_hi();
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_SDA_PIN, GPIO_MODE_PUSHPULL, 0);
    return val;
}

/* ── Hardware USART0 SPI (writes at ~4.8 MHz) ───────────────────────────── */
static void hw_spi_enable(void)
{
    if (hw_spi_active) {
        return;
    }
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_SDA_PIN, GPIO_MODE_PUSHPULL, 0);
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_SCK_PIN, GPIO_MODE_PUSHPULL, 0);

    CMU->CLKEN0 |= CMU_CLKEN0_USART0;
    USART0->EN = 0u;
    USART0->EN = USART_EN_EN;

    USART0->CTRL  = USART_CTRL_SYNC | USART_CTRL_MSBF;
    USART0->FRAME = USART_FRAME_DATABITS_EIGHT;
    uint32_t div = (hal_sysclk_hz() / (2UL * 4800000UL));
    if (div > 0u) {
        div -= 1u;
    }
    USART0->CLKDIV = (div << 8) & 0x7FFFF8UL;

    GPIO_USARTROUTE(0)->TXROUTE  = GPIO_ROUTE(BOARD_EPD_PORT, BOARD_EPD_SDA_PIN);
    GPIO_USARTROUTE(0)->CLKROUTE = GPIO_ROUTE(BOARD_EPD_PORT, BOARD_EPD_SCK_PIN);
    GPIO_USARTROUTE(0)->ROUTEEN  = GPIO_USART_ROUTEEN_TXPEN | GPIO_USART_ROUTEEN_CLKPEN;

    USART0->CMD = USART_CMD_CLEARTX | USART_CMD_CLEARRX | USART_CMD_MASTEREN | USART_CMD_TXEN;
    hw_spi_active = true;
}

static inline void hw_spi_tx(uint8_t b)
{
    while ((USART0->STATUS & USART_STATUS_TXBL) == 0u)
        ;
    USART0->TXDATA = b;
}

static inline void hw_spi_flush(void)
{
    while ((USART0->STATUS & USART_STATUS_TXC) == 0u)
        ;
}

static void epd_cmd_data(uint8_t cmd, const uint8_t *data, uint32_t len)
{
    cs_lo();
    dc_cmd();
    hw_spi_tx(cmd);
    hw_spi_flush();
    if (len > 0u) {
        dc_dat();
        for (uint32_t i = 0; i < len; i++) {
            hw_spi_tx(data[i]);
        }
        hw_spi_flush();
    }
    cs_hi();
    dc_dat();
}

static void epd_cmd0(uint8_t cmd)
{
    epd_cmd_data(cmd, 0, 0u);
}

static void epd_cmd1(uint8_t cmd, uint8_t b0)
{
    epd_cmd_data(cmd, &b0, 1u);
}

/* ── Power & Reset ──────────────────────────────────────────────────────── */
static void epd_power_on(void)
{
    gpio_mode(BOARD_EPD_BUSY_PORT, BOARD_EPD_BUSY_PIN, GPIO_MODE_INPUT, 0);
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_CS_PIN,  GPIO_MODE_PUSHPULL, 1);
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_DC_PIN,  GPIO_MODE_PUSHPULL, 1);
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_RST_PIN, GPIO_MODE_PUSHPULL, 1);
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_SDA_PIN, GPIO_MODE_PUSHPULL, 0);
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_SCK_PIN, GPIO_MODE_PUSHPULL, 0);
    /* P-MOSFET: low = on */
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_PWR_PIN, GPIO_MODE_PUSHPULL, 0);
    delay_ms(20);
}

static void epd_power_off(void)
{
    bb_enable();
    dc_cmd();
    rst_lo();
    cs_lo();
    gpio_clr(BOARD_EPD_PORT, BOARD_EPD_SDA_PIN);
    gpio_clr(BOARD_EPD_PORT, BOARD_EPD_SCK_PIN);
    delay_ms(200);

    /* Cut supply, then disable GPIOs so nothing back-feeds the panel */
    gpio_set(BOARD_EPD_PORT, BOARD_EPD_PWR_PIN);
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_CS_PIN,  GPIO_MODE_DISABLED, 0);
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_DC_PIN,  GPIO_MODE_DISABLED, 0);
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_RST_PIN, GPIO_MODE_DISABLED, 0);
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_SDA_PIN, GPIO_MODE_DISABLED, 0);
    gpio_mode(BOARD_EPD_PORT, BOARD_EPD_SCK_PIN, GPIO_MODE_DISABLED, 0);
    gpio_mode(BOARD_EPD_BUSY_PORT, BOARD_EPD_BUSY_PIN, GPIO_MODE_DISABLED, 0);
}

static bool epd_reset(uint32_t ms_low)
{
    /* Wait 10 ms after releasing RST so the ~1 ms BUSY glitch passes before polling */
    delay_ms(10);
    rst_lo();
    delay_ms(ms_low);
    rst_hi();
    delay_ms(10);
    bool ok = wait_busy(2000u, 0);
    delay_ms(10);
    return ok;
}

static bool epd_read_otp_internal(void)
{
    bb_enable();

    /* Chip ID (0x70 -> expect 0x0D04) */
    bb_cmd(0x70u);
    delay_ms(8);
    uint16_t id = (uint16_t)((uint16_t)bb_read_framed() << 8);
    id |= bb_read_framed();
    chip_id_cached = id;
    if (id != EPD_CHIP_ID_EXPECTED) {
        return false;
    }

    bb_cmd(0x90u);
    delay_ms(8);

    /* OTP start address 0x1500 */
    bb_cmd(0xA2u);
    bb_data_framed(0x00u);
    bb_data_framed(0x15u);
    bb_data_framed(0x00u);
    bb_data_framed(0x00u);
    bb_data_framed(0xE0u);
    delay_ms(10);
    (void)wait_busy(2000u, 0);

    bb_cmd(0x92u);
    (void)bb_read_framed(); /* dummy byte */

    uint8_t bank = 0u;
    otp_buf[0] = bb_read_framed();
    if (otp_buf[0] != EPD_OTP_CHECK_CODE) {
        for (uint32_t i = 1; i < EPD_OTP_BANK1_OFFSET; i++) {
            (void)bb_read_framed();
        }
        otp_buf[0] = bb_read_framed();
        if (otp_buf[0] != EPD_OTP_CHECK_CODE) {
            otp_bank_cached = 0xFFu;
            return false;
        }
        bank = 1u;
    }
    for (uint32_t i = 1; i < EPD_OTP_SIZE; i++) {
        otp_buf[i] = bb_read_framed();
    }

    otp_bank_cached = bank;
    otp_cached = true;
    return true;
}

static void fill_info(struct epd_info *out)
{
    if (!out) {
        return;
    }
    out->chip_id   = chip_id_cached;
    out->otp_bank  = otp_bank_cached;
    out->otp_valid = otp_cached ? 1u : 0u;
    if (otp_cached) {
        out->tres[0] = otp_buf[19];
        out->tres[1] = otp_buf[20];
        out->tres[2] = otp_buf[21];
        out->tres[3] = otp_buf[22];
    }
}

bool epd_probe_otp(struct epd_info *out)
{
    if (out) {
        out->chip_id = 0u;
        out->otp_bank = 0xFFu;
        out->otp_valid = 0u;
        out->pon_ms = 0u;
        out->refresh_ms = 0u;
        out->refresh_ok = 0u;
    }
    epd_power_on();
    (void)epd_reset(20u);
    bool ok = epd_read_otp_internal();
    fill_info(out);
    epd_power_off();
    return ok;
}

static void epd_replay_otp_init(int8_t temp_c)
{
    hw_spi_enable();

    epd_cmd1(0xE6u, (uint8_t)temp_c);
    epd_cmd1(0xE0u, 0x02u);
    epd_cmd0(0xA5u);
    delay_ms(10);
    (void)wait_busy(2000u, 0);

    epd_cmd_data(0x01u, &otp_buf[16], 1u);
    epd_cmd_data(0x00u, &otp_buf[26], 2u);
    epd_cmd_data(0x61u, &otp_buf[19], 4u);
    epd_cmd_data(0x00u, &otp_buf[17], 2u);
    epd_cmd_data(0x06u, &otp_buf[23], 3u);
    epd_cmd_data(0x03u, &otp_buf[30], 3u);
    epd_cmd_data(0xE7u, &otp_buf[33], 1u);
    epd_cmd_data(0x65u, &otp_buf[34], 4u);
    epd_cmd_data(0x30u, &otp_buf[38], 1u);
    epd_cmd_data(0x50u, &otp_buf[39], 1u);
    epd_cmd_data(0x60u, &otp_buf[40], 2u);
    epd_cmd_data(0xE3u, &otp_buf[42], 1u);
    epd_cmd1(0xFFu, 0xA5u);
    epd_cmd_data(0xEFu, &otp_buf[43], 8u);
    epd_cmd_data(0xDCu, &otp_buf[59], 1u);
    epd_cmd_data(0xDDu, &otp_buf[60], 1u);
    epd_cmd_data(0xDEu, &otp_buf[61], 1u);
    epd_cmd_data(0xE8u, &otp_buf[62], 1u);
    epd_cmd_data(0xDAu, &otp_buf[63], 1u);
    epd_cmd1(0xFFu, 0xE3u);
    epd_cmd1(0xE9u, 0x01u);
}

static void epd_dcdc_shutdown(void)
{
    static const uint8_t ps_off[3] = { 0x07u, 0x2Bu, 0x01u };
    static const uint8_t ee_1[2]   = { 0xA0u, 0x1Eu };
    static const uint8_t ee_2[2]   = { 0x00u, 0x00u };

    epd_cmd1(0x02u, 0x00u);
    delay_ms(10);
    (void)wait_busy(5000u, 0);

    epd_cmd_data(0x00u, ps_off, 3u);
    epd_cmd1(0xFFu, 0xA5u);
    delay_ms(400);
    epd_cmd_data(0xEEu, ee_1, 2u);
    delay_ms(4);
    epd_cmd_data(0xEEu, ee_2, 2u);
    delay_ms(3);
    epd_cmd1(0xFFu, 0xE3u);
    delay_ms(6);
}

bool epd_refresh_stream(epd_row_fn gen_row, int8_t temp_c, struct epd_info *out)
{
    if (out) {
        out->pon_ms = 0u;
        out->refresh_ms = 0u;
        out->refresh_ok = 0u;
    }

    epd_power_on();
    (void)epd_reset(20u);

    if (!otp_cached) {
        if (!epd_read_otp_internal()) {
            fill_info(out);
            epd_power_off();
            return false;
        }
        (void)epd_reset(40u);
    }
    fill_info(out);

    epd_replay_otp_init(temp_c);

    /* Stream 800 scanlines x 120 bytes (480 px * 2bpp) under command 0x10 */
    uint8_t row[120];
    cs_lo();
    dc_cmd();
    hw_spi_tx(0x10u);
    hw_spi_flush();
    dc_dat();
    for (uint16_t y = 0; y < BOARD_EPD_HEIGHT; y++) {
        gen_row(y, row);
        for (uint8_t x = 0; x < 120u; x++) {
            hw_spi_tx(row[x]);
        }
    }
    hw_spi_flush();
    cs_hi();

    /* DC/DC power on */
    uint32_t pon_ms = 0u, ref_ms = 0u;
    epd_cmd0(0x04u);
    delay_ms(10);
    bool ok = wait_busy(5000u, &pon_ms);
    if (ok) {
        /* Full refresh (~22 s) */
        epd_cmd1(0x12u, 0x00u);
        delay_ms(10);
        ok = wait_busy(60000u, &ref_ms);
    }

    epd_dcdc_shutdown();
    epd_power_off();

    if (out) {
        out->pon_ms = pon_ms;
        out->refresh_ms = ref_ms;
        out->refresh_ok = ok ? 1u : 0u;
    }
    return ok;
}

/* 4-colour BWRY test pattern (landscape 800 x 480 when held with cable at bottom):
 * - 12 px black frame + 4 px white inner margin
 * - 4 bold colour stripes along the 800 px length: BLACK | WHITE | YELLOW | RED
 * - bottom strip (along short axis) with 16x16 4-colour checker tiles to verify sharp pixels */
static void test_pattern_row(uint16_t y, uint8_t row[120])
{
    for (uint16_t b = 0; b < 120u; b++) {
        uint8_t packed = 0u;
        for (uint8_t s = 0; s < 4u; s++) {
            uint16_t x = (uint16_t)(b * 4u + s);
            uint8_t col;
            if (x < 12u || x >= 468u || y < 12u || y >= 788u) {
                col = EPD_COL_BLACK;
            } else if (x < 18u || x >= 462u || y < 18u || y >= 782u) {
                col = EPD_COL_WHITE;
            } else if (x < 96u) {
                /* Checkerboard band along one edge cycling all 4 colours */
                col = (uint8_t)((((x / 24u) + (y / 24u)) & 3u));
            } else {
                /* Four large 200-px stripes along the 800-px long axis:
                 * Black, White, Yellow, Red */
                uint16_t band = (uint16_t)((y - 18u) * 4u / (782u - 18u));
                if (band == 0u)      col = EPD_COL_BLACK;
                else if (band == 1u) col = EPD_COL_WHITE;
                else if (band == 2u) col = EPD_COL_YELLOW;
                else                 col = EPD_COL_RED;
            }
            packed = (uint8_t)((packed << 2) | (col & 3u));
        }
        row[b] = packed;
    }
}

bool epd_draw_test_pattern(int8_t temp_c, struct epd_info *out)
{
    return epd_refresh_stream(test_pattern_row, temp_c, out);
}

static bool stream_open = false;

bool epd_stream_begin(int8_t temp_c, struct epd_info *out)
{
    if (stream_open) {
        epd_stream_abort();
    }
    if (out) {
        out->pon_ms = 0u;
        out->refresh_ms = 0u;
        out->refresh_ok = 0u;
    }

    epd_power_on();
    (void)epd_reset(20u);

    if (!otp_cached) {
        if (!epd_read_otp_internal()) {
            fill_info(out);
            epd_power_off();
            return false;
        }
        (void)epd_reset(40u);
    }
    fill_info(out);

    epd_replay_otp_init(temp_c);

    cs_lo();
    dc_cmd();
    hw_spi_tx(0x10u);
    hw_spi_flush();
    dc_dat();
    stream_open = true;
    return true;
}

void epd_stream_write(const uint8_t *data, uint32_t len)
{
    if (!stream_open) {
        return;
    }
    for (uint32_t i = 0; i < len; i++) {
        hw_spi_tx(data[i]);
    }
    hw_spi_flush();
}

bool epd_stream_end(struct epd_info *out)
{
    if (!stream_open) {
        return false;
    }
    hw_spi_flush();
    cs_hi();
    stream_open = false;

    uint32_t pon_ms = 0u, ref_ms = 0u;
    epd_cmd0(0x04u);
    delay_ms(10);
    bool ok = wait_busy(5000u, &pon_ms);
    if (ok) {
        epd_cmd1(0x12u, 0x00u);
        delay_ms(10);
        ok = wait_busy(60000u, &ref_ms);
    }

    epd_dcdc_shutdown();
    epd_power_off();

    if (out) {
        out->pon_ms = pon_ms;
        out->refresh_ms = ref_ms;
        out->refresh_ok = ok ? 1u : 0u;
    }
    return ok;
}

void epd_stream_abort(void)
{
    if (!stream_open) {
        return;
    }
    hw_spi_flush();
    cs_hi();
    stream_open = false;
    epd_power_off();
}
