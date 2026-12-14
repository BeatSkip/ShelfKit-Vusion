/**
 * @file ccx.c
 * @brief SPI access to the CC1101 / CC2500, see ccx.h
 *
 * Header byte: bit 7 = read, bit 6 = burst, bits 5:0 = address. Addresses 0x30..0x3D are
 * strobes when written alone and status registers when read with the burst bit set.
 * After CSn falls the chip pulls SO (MISO) low once its crystal runs; every access waits
 * for that.
 */

#include "ccx.h"
#include "hardware/gpio.h"
#include "pico/time.h"

#define HDR_READ    0x80
#define HDR_BURST   0x40

static bool select(const ccx_t *c)
{
    absolute_time_t until = make_timeout_time_us(2000);

    gpio_put(c->cs, 0);
    /* SIO reads the pad whatever function it is set to, so MISO can be watched here */
    while (gpio_get(c->miso)) {
        if (time_reached(until))
            return false;
    }
    return true;
}

static void deselect(const ccx_t *c)
{
    gpio_put(c->cs, 1);
}

void ccx_bus_init(const ccx_t *c, unsigned hz)
{
    spi_init(c->spi, hz);
    spi_set_format(c->spi, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(c->sck, GPIO_FUNC_SPI);
    gpio_set_function(c->mosi, GPIO_FUNC_SPI);
    gpio_set_function(c->miso, GPIO_FUNC_SPI);
    gpio_init(c->cs);
    gpio_put(c->cs, 1);
    gpio_set_dir(c->cs, GPIO_OUT);
}

bool ccx_reset(const ccx_t *c)
{
    uint8_t cmd = CCX_SRES;
    bool ok;

    /* SWRS061 19.1.2: strobe CSn low/high, hold high >= 40 us, then SRES */
    gpio_put(c->cs, 0);
    sleep_us(10);
    gpio_put(c->cs, 1);
    sleep_us(45);
    if (!select(c)) {
        deselect(c);
        return false;
    }
    spi_write_blocking(c->spi, &cmd, 1);
    /* SO goes low again when the reset is done */
    ok = select(c);
    deselect(c);
    return ok;
}

uint8_t ccx_strobe(const ccx_t *c, uint8_t cmd)
{
    uint8_t st = 0xFF;

    if (select(c))
        spi_write_read_blocking(c->spi, &cmd, &st, 1);
    deselect(c);
    return st;
}

void ccx_write(const ccx_t *c, uint8_t addr, uint8_t value)
{
    uint8_t buf[2] = { (uint8_t)(addr & 0x3F), value };

    if (select(c))
        spi_write_blocking(c->spi, buf, 2);
    deselect(c);
}

uint8_t ccx_read(const ccx_t *c, uint8_t addr)
{
    uint8_t tx[2] = { (uint8_t)(HDR_READ | (addr & 0x3F)), 0 };
    uint8_t rx[2] = { 0, 0 };

    if (select(c))
        spi_write_read_blocking(c->spi, tx, rx, 2);
    deselect(c);
    return rx[1];
}

void ccx_write_burst(const ccx_t *c, uint8_t addr, const uint8_t *data, unsigned n)
{
    uint8_t hdr = (uint8_t)(HDR_BURST | (addr & 0x3F));

    if (select(c)) {
        spi_write_blocking(c->spi, &hdr, 1);
        spi_write_blocking(c->spi, data, n);
    }
    deselect(c);
}

void ccx_read_burst(const ccx_t *c, uint8_t addr, uint8_t *data, unsigned n)
{
    uint8_t hdr = (uint8_t)(HDR_READ | HDR_BURST | (addr & 0x3F));

    if (select(c)) {
        spi_write_blocking(c->spi, &hdr, 1);
        spi_read_blocking(c->spi, 0, data, n);
    }
    deselect(c);
}

static uint8_t status_once(const ccx_t *c, uint8_t addr)
{
    uint8_t tx[2] = { (uint8_t)(HDR_READ | HDR_BURST | (addr & 0x3F)), 0 };
    uint8_t rx[2] = { 0, 0 };

    if (select(c))
        spi_write_read_blocking(c->spi, tx, rx, 2);
    deselect(c);
    return rx[1];
}

uint8_t ccx_status(const ccx_t *c, uint8_t addr)
{
    uint8_t a = status_once(c, addr), b;
    int i;

    for (i = 0; i < 8; i++) {
        b = status_once(c, addr);
        if (a == b)
            return a;
        a = b;
    }
    return a;
}

void ccx_write_table(const ccx_t *c, const uint8_t (*table)[2], unsigned n)
{
    unsigned i;

    for (i = 0; i < n; i++)
        ccx_write(c, table[i][0], table[i][1]);
}

void ccx_idle(const ccx_t *c)
{
    absolute_time_t until = make_timeout_time_ms(5);

    ccx_strobe(c, CCX_SIDLE);
    while ((ccx_status(c, CCX_MARCSTATE) & 0x1F) != CCX_MS_IDLE && !time_reached(until))
        ;
}

void ccx_calibrate(const ccx_t *c)
{
    absolute_time_t until;

    ccx_idle(c);
    ccx_strobe(c, CCX_SCAL);
    sleep_us(50);                       /* let MARCSTATE leave IDLE */
    until = make_timeout_time_ms(2);    /* ~0.72 ms at 26 MHz */
    while ((ccx_status(c, CCX_MARCSTATE) & 0x1F) != CCX_MS_IDLE && !time_reached(until))
        ;
}
