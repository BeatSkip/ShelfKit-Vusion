/**
 * @file spiflash.c
 * @brief External SPI NOR flash driver on USART1 (Ganymede / RFRTx026D)
 *
 * Pins from board.h:
 *   MOSI = PB00, SCK = PA00, MISO = PA04, nCS = PA05, PWR = PA06 (low = on).
 */

#include "spiflash.h"
#include "efr32fg22.h"
#include "board.h"
#include "hal.h"

#define PIN_PORT(x) ((uint8_t)((x) >> 4))
#define PIN_NUM(x)  ((uint8_t)((x) & 0x0Fu))

static uint8_t spi_xfer(uint8_t b)
{
    while ((USART1->STATUS & USART_STATUS_TXBL) == 0u)
        ;
    USART1->TXDATA = b;
    while ((USART1->STATUS & USART_STATUS_RXDATAV) == 0u)
        ;
    return (uint8_t)USART1->RXDATA;
}

static inline void cs_low(void)
{
    gpio_clr(PIN_PORT(BOARD_FLASH_CS), PIN_NUM(BOARD_FLASH_CS));
}

static inline void cs_high(void)
{
    gpio_set(PIN_PORT(BOARD_FLASH_CS), PIN_NUM(BOARD_FLASH_CS));
}

void spiflash_open(void)
{
    /* Power on external flash (P-MOSFET, low = on) */
    gpio_mode(PIN_PORT(BOARD_FLASH_CS),   PIN_NUM(BOARD_FLASH_CS),   GPIO_MODE_PUSHPULL, 1);
    gpio_mode(PIN_PORT(BOARD_FLASH_SCK),  PIN_NUM(BOARD_FLASH_SCK),  GPIO_MODE_PUSHPULL, 0);
    gpio_mode(PIN_PORT(BOARD_FLASH_MOSI), PIN_NUM(BOARD_FLASH_MOSI), GPIO_MODE_PUSHPULL, 0);
    gpio_mode(PIN_PORT(BOARD_FLASH_MISO), PIN_NUM(BOARD_FLASH_MISO), GPIO_MODE_INPUT,    0);
    gpio_mode(PIN_PORT(BOARD_FLASH_PWR),  PIN_NUM(BOARD_FLASH_PWR),  GPIO_MODE_PUSHPULL, 0);
    delay_ms(5);

    CMU->CLKEN0 |= CMU_CLKEN0_USART1;

    USART1->EN = 0u;
    USART1->EN = USART_EN_EN;

    /* SPI Mode 0 (CLKPOL=0, CLKPHA=0), MSB first, synchronous master, ~4 MHz */
    USART1->CTRL  = USART_CTRL_SYNC | USART_CTRL_MSBF;
    USART1->FRAME = USART_FRAME_DATABITS_EIGHT;
    uint32_t div = (hal_sysclk_hz() / (2UL * 4000000UL));
    if (div > 0u) {
        div -= 1u;
    }
    USART1->CLKDIV = (div << 8) & 0x7FFFF8UL;

    GPIO_USARTROUTE(1)->TXROUTE  = GPIO_ROUTE(PIN_PORT(BOARD_FLASH_MOSI), PIN_NUM(BOARD_FLASH_MOSI));
    GPIO_USARTROUTE(1)->RXROUTE  = GPIO_ROUTE(PIN_PORT(BOARD_FLASH_MISO), PIN_NUM(BOARD_FLASH_MISO));
    GPIO_USARTROUTE(1)->CLKROUTE = GPIO_ROUTE(PIN_PORT(BOARD_FLASH_SCK),  PIN_NUM(BOARD_FLASH_SCK));
    GPIO_USARTROUTE(1)->ROUTEEN  = GPIO_USART_ROUTEEN_TXPEN | GPIO_USART_ROUTEEN_RXPEN | GPIO_USART_ROUTEEN_CLKPEN;

    USART1->CMD = USART_CMD_CLEARTX | USART_CMD_CLEARRX | USART_CMD_MASTEREN | USART_CMD_TXEN | USART_CMD_RXEN;

    /* Release from deep power-down just in case */
    cs_low();
    (void)spi_xfer(0xABu);
    cs_high();
    delay_us(50);
}

void spiflash_close(void)
{
    cs_high();
    USART1->CMD = USART_CMD_TXDIS | USART_CMD_RXDIS;
    GPIO_USARTROUTE(1)->ROUTEEN = 0u;
    USART1->EN = 0u;
    CMU->CLKEN0 &= ~CMU_CLKEN0_USART1;

    /* Park pins low/disabled before cutting supply so nothing back-feeds the flash */
    gpio_mode(PIN_PORT(BOARD_FLASH_CS),   PIN_NUM(BOARD_FLASH_CS),   GPIO_MODE_DISABLED, 0);
    gpio_mode(PIN_PORT(BOARD_FLASH_SCK),  PIN_NUM(BOARD_FLASH_SCK),  GPIO_MODE_DISABLED, 0);
    gpio_mode(PIN_PORT(BOARD_FLASH_MOSI), PIN_NUM(BOARD_FLASH_MOSI), GPIO_MODE_DISABLED, 0);
    gpio_mode(PIN_PORT(BOARD_FLASH_MISO), PIN_NUM(BOARD_FLASH_MISO), GPIO_MODE_DISABLED, 0);
    gpio_mode(PIN_PORT(BOARD_FLASH_PWR),  PIN_NUM(BOARD_FLASH_PWR),  GPIO_MODE_PUSHPULL, 1);
}

void spiflash_jedec_id(uint8_t id[3])
{
    cs_low();
    (void)spi_xfer(0x9Fu);
    id[0] = spi_xfer(0xFFu);
    id[1] = spi_xfer(0xFFu);
    id[2] = spi_xfer(0xFFu);
    cs_high();
}

void spiflash_read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    cs_low();
    (void)spi_xfer(0x03u);
    (void)spi_xfer((uint8_t)(addr >> 16));
    (void)spi_xfer((uint8_t)(addr >> 8));
    (void)spi_xfer((uint8_t)(addr));
    for (uint32_t i = 0; i < len; i++) {
        buf[i] = spi_xfer(0xFFu);
    }
    cs_high();
}

static bool wait_ready(uint32_t timeout_ms)
{
    for (uint32_t elapsed = 0; elapsed < timeout_ms; elapsed++) {
        cs_low();
        (void)spi_xfer(0x05u);
        uint8_t sr = spi_xfer(0xFFu);
        cs_high();
        if ((sr & 0x01u) == 0u) {
            return true;
        }
        delay_ms(1);
    }
    return false;
}

static void write_enable(void)
{
    cs_low();
    (void)spi_xfer(0x06u);
    cs_high();
}

bool spiflash_erase_sector(uint32_t addr)
{
    write_enable();
    cs_low();
    (void)spi_xfer(0x20u);
    (void)spi_xfer((uint8_t)(addr >> 16));
    (void)spi_xfer((uint8_t)(addr >> 8));
    (void)spi_xfer((uint8_t)(addr));
    cs_high();
    return wait_ready(500u);
}

bool spiflash_page_program(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    if (len == 0u || len > 256u) {
        return false;
    }
    write_enable();
    cs_low();
    (void)spi_xfer(0x02u);
    (void)spi_xfer((uint8_t)(addr >> 16));
    (void)spi_xfer((uint8_t)(addr >> 8));
    (void)spi_xfer((uint8_t)(addr));
    for (uint32_t i = 0; i < len; i++) {
        (void)spi_xfer(buf[i]);
    }
    cs_high();
    return wait_ready(20u);
}
