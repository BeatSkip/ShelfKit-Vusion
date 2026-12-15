/**
 * @file main.c
 * @brief EFR32FG22 OTA bootloader for Ganymede (16 KB @ 0x00000000)
 *
 * Checks W25Q80 SPI flash at 0x000000 for a committed `efr32_ota_hdr` ("GOTA").
 * If present and valid (header CRC-32, matching board_id, valid Cortex-M vector
 * table at 0x4000, full payload IEEE CRC-32, and 'SKBD' board marker inside the
 * binary), erases and reprograms internal flash 0x00004000+ via RAM-resident
 * EFR32FG22 MSC routines, verifies the programmed internal flash CRC-32, erases
 * the W25Q80 staging header sector, and jumps to the application at 0x00004000.
 */

#include <libmftypes.h>
#include <stdint.h>
#include <stdbool.h>
#include "efr32fg22.h"
#include "board.h"
#include "shelfboard.h"
#include "efr32_ota.h"

#define FLASH_MOSI_PORT ((BOARD_FLASH_MOSI >> 4) & 0xFu)
#define FLASH_MOSI_PIN  (BOARD_FLASH_MOSI & 0xFu)
#define FLASH_MISO_PORT ((BOARD_FLASH_MISO >> 4) & 0xFu)
#define FLASH_MISO_PIN  (BOARD_FLASH_MISO & 0xFu)
#define FLASH_SCK_PORT  ((BOARD_FLASH_SCK  >> 4) & 0xFu)
#define FLASH_SCK_PIN   (BOARD_FLASH_SCK  & 0xFu)
#define FLASH_CS_PORT   ((BOARD_FLASH_CS   >> 4) & 0xFu)
#define FLASH_CS_PIN    (BOARD_FLASH_CS   & 0xFu)
#define FLASH_PWR_PORT  ((BOARD_FLASH_PWR  >> 4) & 0xFu)
#define FLASH_PWR_PIN   (BOARD_FLASH_PWR  & 0xFu)

/* Short busy delay (boots on ~19 MHz FSRCO/HFRCO; ~4 cycles per iteration) */
static void spin_ms(uint32_t ms)
{
    volatile uint32_t n = ms * 4800UL;
    while (n--) {
        __asm volatile ("nop");
    }
}

/* ── Minimal GPIO helpers ──────────────────────────────────────────────── */

static void pin_mode(uint8_t port, uint8_t pin, uint32_t mode)
{
    volatile uint32_t *reg = (pin < 8u) ? &GPIO_P(port)->MODEL : &GPIO_P(port)->MODEH;
    uint32_t sh = (uint32_t)(pin & 7u) * 4u;
    *reg = (*reg & ~(0xFUL << sh)) | ((mode & 0xFUL) << sh);
}

static void pin_set(uint8_t port, uint8_t pin, bool high)
{
    if (high) GPIO_P_SET(port)->DOUT = (1UL << pin);
    else      GPIO_P_CLR(port)->DOUT = (1UL << pin);
}

/* ── Minimal W25Q80 SPI driver on USART1 ───────────────────────────────── */

static void spi_open(void)
{
    CMU_CLKEN0_SET = CMU_CLKEN0_GPIO | CMU_CLKEN0_USART1;

    /* Power on W25Q80 (PA06 active low) */
    pin_set(FLASH_PWR_PORT, FLASH_PWR_PIN, false);
    pin_mode(FLASH_PWR_PORT, FLASH_PWR_PIN, GPIO_MODE_PUSHPULL);

    pin_set(FLASH_CS_PORT, FLASH_CS_PIN, true);
    pin_mode(FLASH_CS_PORT, FLASH_CS_PIN, GPIO_MODE_PUSHPULL);
    pin_mode(FLASH_MOSI_PORT, FLASH_MOSI_PIN, GPIO_MODE_PUSHPULL);
    pin_mode(FLASH_SCK_PORT, FLASH_SCK_PIN, GPIO_MODE_PUSHPULL);
    pin_mode(FLASH_MISO_PORT, FLASH_MISO_PIN, GPIO_MODE_INPUT);

    spin_ms(5);

    USART1->EN = USART_EN_EN;
    USART1->CMD = USART_CMD_RXDIS | USART_CMD_TXDIS | USART_CMD_CLEARRX | USART_CMD_CLEARTX;
    USART1->CTRL = USART_CTRL_SYNC | USART_CTRL_MSBF;
    USART1->FRAME = USART_FRAME_DATABITS_EIGHT;
    USART1->CLKDIV = (3UL << 8);   /* ~2.4 MHz at 19 MHz PCLK */

    GPIO_USARTROUTE(1)->TXROUTE  = GPIO_ROUTE(FLASH_MOSI_PORT, FLASH_MOSI_PIN);
    GPIO_USARTROUTE(1)->RXROUTE  = GPIO_ROUTE(FLASH_MISO_PORT, FLASH_MISO_PIN);
    GPIO_USARTROUTE(1)->CLKROUTE = GPIO_ROUTE(FLASH_SCK_PORT,  FLASH_SCK_PIN);
    GPIO_USARTROUTE(1)->ROUTEEN  = GPIO_USART_ROUTEEN_TXPEN | GPIO_USART_ROUTEEN_RXPEN | GPIO_USART_ROUTEEN_CLKPEN;

    USART1->CMD = USART_CMD_MASTEREN | USART_CMD_TXEN | USART_CMD_RXEN;
}

static void spi_close(void)
{
    USART1->CMD = USART_CMD_RXDIS | USART_CMD_TXDIS | USART_CMD_CLEARRX | USART_CMD_CLEARTX;
    USART1->EN = 0u;
    GPIO_USARTROUTE(1)->ROUTEEN = 0u;

    pin_mode(FLASH_MOSI_PORT, FLASH_MOSI_PIN, GPIO_MODE_DISABLED);
    pin_mode(FLASH_MISO_PORT, FLASH_MISO_PIN, GPIO_MODE_DISABLED);
    pin_mode(FLASH_SCK_PORT,  FLASH_SCK_PIN,  GPIO_MODE_DISABLED);
    pin_mode(FLASH_CS_PORT,   FLASH_CS_PIN,   GPIO_MODE_DISABLED);

    /* Power off W25Q80 (PA06 high) */
    pin_set(FLASH_PWR_PORT, FLASH_PWR_PIN, true);
    pin_mode(FLASH_PWR_PORT, FLASH_PWR_PIN, GPIO_MODE_PUSHPULL);
}

static uint8_t spi_xfer(uint8_t b)
{
    while (!(USART1->STATUS & USART_STATUS_TXBL)) ;
    USART1->TXDATA = b;
    while (!(USART1->STATUS & USART_STATUS_RXDATAV)) ;
    return (uint8_t)USART1->RXDATA;
}

static void w25_read(uint32_t addr, uint8_t *dst, uint32_t len)
{
    pin_set(FLASH_CS_PORT, FLASH_CS_PIN, false);
    spi_xfer(0x03u);
    spi_xfer((uint8_t)(addr >> 16));
    spi_xfer((uint8_t)(addr >> 8));
    spi_xfer((uint8_t)addr);
    for (uint32_t i = 0; i < len; i++) {
        dst[i] = spi_xfer(0xFFu);
    }
    pin_set(FLASH_CS_PORT, FLASH_CS_PIN, true);
}

static void w25_wait_ready(void)
{
    for (uint32_t n = 0; n < 200000UL; n++) {
        pin_set(FLASH_CS_PORT, FLASH_CS_PIN, false);
        spi_xfer(0x05u);
        uint8_t sr = spi_xfer(0xFFu);
        pin_set(FLASH_CS_PORT, FLASH_CS_PIN, true);
        if ((sr & 0x01u) == 0u) {
            return;
        }
    }
}

static void w25_erase_sector_4k(uint32_t addr)
{
    pin_set(FLASH_CS_PORT, FLASH_CS_PIN, false);
    spi_xfer(0x06u); /* WREN */
    pin_set(FLASH_CS_PORT, FLASH_CS_PIN, true);

    pin_set(FLASH_CS_PORT, FLASH_CS_PIN, false);
    spi_xfer(0x20u); /* Sector Erase 4 KB */
    spi_xfer((uint8_t)(addr >> 16));
    spi_xfer((uint8_t)(addr >> 8));
    spi_xfer((uint8_t)addr);
    pin_set(FLASH_CS_PORT, FLASH_CS_PIN, true);

    w25_wait_ready();
}

/* ── RAM-resident EFR32FG22 MSC flash erase & word-program ─────────────── */

__attribute__((noinline, section(".ramfunc")))
static uint32_t msc_erase_page(uint32_t page_addr)
{
    while (MSC->STATUS & MSC_STATUS_BUSY) ;
    MSC->ADDRB    = page_addr;
    MSC->WRITECMD = MSC_WRITECMD_ERASEPAGE;
    while (MSC->STATUS & MSC_STATUS_BUSY) ;
    return MSC->STATUS & MSC_STATUS_ERR_MASK;
}

__attribute__((noinline, section(".ramfunc")))
static uint32_t msc_write_words(uint32_t dst_addr, const uint32_t *words, uint32_t count)
{
    while (MSC->STATUS & MSC_STATUS_BUSY) ;
    MSC->ADDRB = dst_addr;
    if (MSC->STATUS & MSC_STATUS_ERR_MASK) {
        return MSC->STATUS & MSC_STATUS_ERR_MASK;
    }
    for (uint32_t i = 0; i < count; i++) {
        while (!(MSC->STATUS & MSC_STATUS_WDATAREADY)) ;
        MSC->WDATA = words[i];
    }
    MSC->WRITECMD = MSC_WRITECMD_WRITEEND;
    while (MSC->STATUS & MSC_STATUS_BUSY) ;
    return MSC->STATUS & MSC_STATUS_ERR_MASK;
}

/* ── Validation helpers ────────────────────────────────────────────────── */

static bool valid_app_vectors(uint32_t sp, uint32_t reset)
{
    if (sp < EFR32_SRAM_BASE || sp > EFR32_SRAM_END || (sp & 3UL) != 0u) {
        return false;
    }
    if (reset < EFR32_APP_BASE || reset >= (EFR32_APP_BASE + EFR32_APP_MAX) || (reset & 1UL) == 0u) {
        return false;
    }
    return true;
}

static bool verify_staged_image(const struct efr32_ota_hdr *hdr)
{
    if (hdr->magic != EFR32_OTA_MAGIC) {
        return false;
    }
    if (hdr->hdr_crc32 != efr32_crc32((const uint8_t *)hdr, 16u)) {
        return false;
    }
    if (hdr->board_id != SHELF_BOARD_ID || hdr->board_inv != (uint8_t)~hdr->board_id) {
        return false;
    }
    if (hdr->length < 256UL || hdr->length > EFR32_APP_MAX) {
        return false;
    }

    uint8_t buf[256];
    w25_read(EFR32_OTA_IMG_ADDR, buf, 8u);
    uint32_t sp    = (uint32_t)buf[0] | ((uint32_t)buf[1] << 8) | ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 24);
    uint32_t reset = (uint32_t)buf[4] | ((uint32_t)buf[5] << 8) | ((uint32_t)buf[6] << 16) | ((uint32_t)buf[7] << 24);
    if (!valid_app_vectors(sp, reset)) {
        return false;
    }

    /* Stream full image to verify IEEE CRC-32 and 'SKBD' board marker */
    uint32_t crc = 0xFFFFFFFFUL;
    uint8_t  bd_state = 0u;
    uint8_t  bd_id = 0u;
    uint32_t off = 0u;

    while (off < hdr->length) {
        uint32_t n = hdr->length - off;
        if (n > sizeof(buf)) n = sizeof(buf);
        w25_read(EFR32_OTA_IMG_ADDR + off, buf, n);
        crc = efr32_crc32_update(crc, buf, n);

        /* Scan for 'S','K','B','D', id, ~id (XOR 0x20 so marker doesn't appear in bootloader) */
        for (uint32_t i = 0; i < n && bd_state < 6u; i++) {
            uint8_t c = buf[i];
            if (bd_state == 4u) {
                bd_id = c;
                bd_state = 5u;
            } else if (bd_state == 5u) {
                bd_state = (c == (uint8_t)~bd_id && bd_id == SHELF_BOARD_ID) ? 6u : 0u;
            } else {
                uint8_t want = (bd_state == 0u) ? 's' : (bd_state == 1u) ? 'k' : (bd_state == 2u) ? 'b' : 'd';
                if ((uint8_t)(c ^ 0x20u) == want) bd_state++;
                else bd_state = ((uint8_t)(c ^ 0x20u) == 's') ? 1u : 0u;
            }
        }
        off += n;
    }

    return (~crc == hdr->crc32) && (bd_state == 6u);
}

static bool apply_ota(const struct efr32_ota_hdr *hdr)
{
    CMU_CLKEN1_SET = CMU_CLKEN1_MSC;
    MSC->LOCK      = MSC_LOCK_UNLOCK;
    MSC->WRITECTRL = MSC_WRITECTRL_WREN;

    /* 1. Erase every 8 KB page needed from EFR32_APP_BASE */
    uint32_t end_addr = EFR32_APP_BASE + hdr->length;
    for (uint32_t page = EFR32_APP_BASE; page < end_addr; page += EFR32_FLASH_PAGE_SIZE) {
        if (msc_erase_page(page) != 0u) {
            MSC->WRITECTRL = 0u;
            MSC->LOCK = 0u;
            return false;
        }
    }

    /* 2. Copy image from W25Q80 to internal flash in 256-byte chunks */
    uint32_t words[64];
    uint8_t *bytes = (uint8_t *)words;
    uint32_t off = 0u;

    while (off < hdr->length) {
        uint32_t n = hdr->length - off;
        if (n > 256u) n = 256u;
        for (uint32_t i = 0; i < 256u; i++) bytes[i] = 0xFFu;
        w25_read(EFR32_OTA_IMG_ADDR + off, bytes, n);

        uint32_t nwords = (n + 3u) >> 2;
        if (msc_write_words(EFR32_APP_BASE + off, words, nwords) != 0u) {
            MSC->WRITECTRL = 0u;
            MSC->LOCK = 0u;
            return false;
        }
        off += n;
    }

    MSC->WRITECTRL = 0u;
    MSC->LOCK = 0u;
    __asm volatile ("dsb\n isb");

    /* 3. Verify internal flash matches the committed CRC-32 */
    const uint8_t *app_flash = (const uint8_t *)EFR32_APP_BASE;
    if (efr32_crc32(app_flash, hdr->length) != hdr->crc32) {
        return false;
    }

    /* 4. Consume staging header so next reset boots straight into the new app */
    w25_erase_sector_4k(EFR32_OTA_HDR_ADDR);
    return true;
}

static void jump_to_app(void)
{
    const uint32_t *vt = (const uint32_t *)EFR32_APP_BASE;
    uint32_t sp    = vt[0];
    uint32_t reset = vt[1];

    if (!valid_app_vectors(sp, reset)) {
        for (;;) {
            __asm volatile ("wfi");
        }
    }

    __asm volatile ("cpsid i" ::: "memory");
    *(volatile uint32_t *)0xE000ED08UL = EFR32_APP_BASE; /* SCB->VTOR */
    __asm volatile ("dsb\n isb");
    __asm volatile (
        "msr msp, %0\n"
        "cpsie i\n"
        "bx  %1\n"
        :: "r"(sp), "r"(reset) : "memory"
    );
    for (;;) ;
}

int main(void)
{
    spi_open();

    /* Wake W25Q80 in case it was in deep power-down */
    pin_set(FLASH_CS_PORT, FLASH_CS_PIN, false);
    spi_xfer(0xABu);
    pin_set(FLASH_CS_PORT, FLASH_CS_PIN, true);
    spin_ms(1);

    struct efr32_ota_hdr hdr;
    w25_read(EFR32_OTA_HDR_ADDR, (uint8_t *)&hdr, sizeof(hdr));
    if (verify_staged_image(&hdr)) {
        (void)apply_ota(&hdr);
    }

    spi_close();
    jump_to_app();
    return 0;
}
