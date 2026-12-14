/**
 * @file flash.c
 * @brief Minimal SPI NOR flash driver (25-series command set)
 */

#include <libmf.h>

#include "flash.h"
#include "img_rx.h"
#include "pwr.h"
#include "shelf_config.h"
#include "rail.h"
#include "spi.h"

#define CMD_READ        0x03    /* read data, 3-byte address */
#define CMD_JEDEC_ID    0x9F    /* read JEDEC ID */
#define CMD_RELEASE_PD  0xAB    /* release from deep power-down */
#define CMD_DEEP_PD     0xB9    /* deep power-down: ~25 uA standby -> ~1-5 uA */
#define CMD_WREN        0x06    /* write enable */
#define CMD_PP          0x02    /* page program, 3-byte address */
#define CMD_SE          0x20    /* erase 4 KiB sector, 3-byte address */
#define CMD_RDSR        0x05    /* read status register */

#define FLASH_PAGE      256     /* page-program granularity */
#define FLASH_SECTOR    4096    /* sector-erase granularity */

void extflash_power_up(void)
{
#if SHELF_FLASH_POWER_ON
    uint8_t was_on = pwr_is_on();
    pwr_on();
    if (!was_on)
        delay(5000);                /* the switched rail and the flash need a moment */
#endif
}

void extflash_power_down(void)
{
#if SHELF_FLASH_POWER_ON
    if (!RAIL_HOLD()) {
        /* Never cut the shared rail while the panel is open or refreshing: panel_off()
         * will power it down once the waveform finishes. */
        if (!img_rx_active())
            pwr_off();              /* battery saver: the rail goes, the flash with it */
        return;
    }
#endif
    {
    /* With SHELF_NFC_RAIL_HOLD the rail stays up: the NFC chip shares it and can
     * only drive its open-drain field-detect output while it has VCC. Left unpowered
     * that pin floats, oscillates, and each edge wakes the tag.
     *
     * So the flash stays powered too, and would sit in standby (~25 uA) for the
     * tag's whole life. Put it in deep power-down instead. Every path that uses the
     * flash already does power_up, spi_init, extflash_release_powerdown first, and
     * cpu_reset() releases it before the bootloader looks for an OTA image.
     * spi_init() here because a Sleep wake resets the SPI master and a transfer on
     * a dead master waits forever for its done flag. */
    spi_init();
    spi_select(SPI_DEV_FLASH);
    spi_transfer(CMD_DEEP_PD);
    spi_deselect(SPI_DEV_FLASH);
    }
}

uint8_t extflash_probe(void)
{
    uint8_t id[3];

    extflash_read_jedec_id(id);
    /* a chip that is not powered, or not on the bus, reads back all 0xFF or 0x00 */
    return (id[0] != 0xFF || id[1] != 0xFF || id[2] != 0xFF) &&
           (id[0] != 0x00 || id[1] != 0x00 || id[2] != 0x00);
}

void extflash_release_powerdown(void)
{
    spi_select(SPI_DEV_FLASH);
    spi_transfer(CMD_RELEASE_PD);
    spi_deselect(SPI_DEV_FLASH);
    delay(50);                  /* tRES1: 3-35 us depending on the part */
}

void extflash_read_jedec_id(uint8_t id[3])
{
    spi_select(SPI_DEV_FLASH);
    spi_transfer(CMD_JEDEC_ID);
    id[0] = spi_transfer(0x00);
    id[1] = spi_transfer(0x00);
    id[2] = spi_transfer(0x00);
    spi_deselect(SPI_DEV_FLASH);
}

void extflash_read(uint32_t addr, uint8_t *buf, uint16_t len)
{
    spi_select(SPI_DEV_FLASH);
    spi_transfer(CMD_READ);
    spi_transfer((uint8_t)(addr >> 16));
    spi_transfer((uint8_t)(addr >> 8));
    spi_transfer((uint8_t)addr);
    spi_read(buf, len);             /* clocks len bytes out of the chip */
    spi_deselect(SPI_DEV_FLASH);
}

uint8_t extflash_wait_ready(uint16_t polls) __reentrant
{
    uint16_t n = polls;
    uint8_t status;

    for (;;) {
        spi_select(SPI_DEV_FLASH);
        spi_transfer(CMD_RDSR);
        status = spi_transfer(0x00);
        spi_deselect(SPI_DEV_FLASH);
        if (!(status & 0x01))       /* bit 0 = write/erase in progress */
            return 1;
        if (!--n)
            return 0;               /* never hang the tag on a dead SPI bus */
        delay(1000);
    }
}

static void flash_write_enable(void)
{
    spi_select(SPI_DEV_FLASH);
    spi_transfer(CMD_WREN);
    spi_deselect(SPI_DEV_FLASH);
}

uint8_t extflash_write(uint32_t addr, const uint8_t *buf, uint16_t len) __reentrant
{
    while (len) {
        uint16_t room = (uint16_t)(FLASH_PAGE - (addr & (FLASH_PAGE - 1)));
        uint16_t n = (len < room) ? len : room;

        if (!extflash_wait_ready(FLASH_POLL_MS_PROGRAM))
            return 0;
        flash_write_enable();
        spi_select(SPI_DEV_FLASH);
        spi_transfer(CMD_PP);
        spi_transfer((uint8_t)(addr >> 16));
        spi_transfer((uint8_t)(addr >> 8));
        spi_transfer((uint8_t)addr);
        spi_write(buf, n);
        spi_deselect(SPI_DEV_FLASH);

        addr += n;
        buf += n;
        len -= n;
    }
    return extflash_wait_ready(FLASH_POLL_MS_PROGRAM);
}

uint8_t extflash_erase(uint32_t addr, uint16_t len) __reentrant
{
    while (len) {
        if (!extflash_wait_ready(FLASH_POLL_MS_PROGRAM))
            return 0;
        flash_write_enable();
        spi_select(SPI_DEV_FLASH);
        spi_transfer(CMD_SE);
        spi_transfer((uint8_t)(addr >> 16));
        spi_transfer((uint8_t)(addr >> 8));
        spi_transfer((uint8_t)addr);
        spi_deselect(SPI_DEV_FLASH);

        addr += FLASH_SECTOR;
        len = (len > FLASH_SECTOR) ? (uint16_t)(len - FLASH_SECTOR) : 0;
    }
    return extflash_wait_ready(FLASH_POLL_MS_ERASE);
}
