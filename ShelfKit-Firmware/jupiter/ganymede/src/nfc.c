/**
 * @file nfc.c
 * @brief NXP NTAG I2C (0x55) driver on I2C0 (Ganymede / RFRTx026D)
 *
 * Pins from board.h:
 *   SDA = PD02, SCL = PD03, PWR = PC05 (high = on, 10 ms warm-up).
 */

#include "nfc.h"
#include "efr32fg22.h"
#include "board.h"
#include "hal.h"

#define PIN_PORT(x)     ((uint8_t)((x) >> 4))
#define PIN_NUM(x)      ((uint8_t)((x) & 0x0Fu))
#define NTAG_ADDR_W     ((0x55u << 1) | 0u)
#define NTAG_ADDR_R     ((0x55u << 1) | 1u)
#define I2C_GUARD       200000UL

static void nfc_open(void)
{
    gpio_mode(PIN_PORT(BOARD_NFC_SCL), PIN_NUM(BOARD_NFC_SCL), GPIO_MODE_WIREDANDFILTER, 1);
    gpio_mode(PIN_PORT(BOARD_NFC_SDA), PIN_NUM(BOARD_NFC_SDA), GPIO_MODE_WIREDANDFILTER, 1);
    gpio_mode(PIN_PORT(BOARD_NFC_PWR), PIN_NUM(BOARD_NFC_PWR), GPIO_MODE_PUSHPULL, 1);
    delay_ms(12);

    CMU->CLKEN0 |= CMU_CLKEN0_I2C0;

    GPIO_I2CROUTE(0)->SDAROUTE = GPIO_ROUTE(PIN_PORT(BOARD_NFC_SDA), PIN_NUM(BOARD_NFC_SDA));
    GPIO_I2CROUTE(0)->SCLROUTE = GPIO_ROUTE(PIN_PORT(BOARD_NFC_SCL), PIN_NUM(BOARD_NFC_SCL));
    GPIO_I2CROUTE(0)->ROUTEEN  = GPIO_I2C_ROUTEEN_SDAPEN | GPIO_I2C_ROUTEEN_SCLPEN;

    I2C0->EN = 0u;
    I2C0->EN = I2C_EN_EN;

    /* ~90 kHz standard mode (N_low + N_high = 8) */
    I2C0->CLKDIV = hal_sysclk_hz() / (8UL * 90000UL);
    I2C0->CTRL   = I2C_CTRL_AUTOSN;
    I2C0->CMD    = I2C_CMD_ABORT | I2C_CMD_CLEARPC | I2C_CMD_CLEARTX;
    I2C0_CLR->IF = 0xFFFFFFFFUL;
}

static void nfc_close(void)
{
    I2C0->CMD = I2C_CMD_ABORT;
    I2C0->EN = 0u;
    GPIO_I2CROUTE(0)->ROUTEEN = 0u;
    CMU->CLKEN0 &= ~CMU_CLKEN0_I2C0;

    gpio_mode(PIN_PORT(BOARD_NFC_PWR), PIN_NUM(BOARD_NFC_PWR), GPIO_MODE_DISABLED, 0);
    gpio_mode(PIN_PORT(BOARD_NFC_SCL), PIN_NUM(BOARD_NFC_SCL), GPIO_MODE_DISABLED, 0);
    gpio_mode(PIN_PORT(BOARD_NFC_SDA), PIN_NUM(BOARD_NFC_SDA), GPIO_MODE_DISABLED, 0);
}

static bool i2c_wait_ack(void)
{
    for (uint32_t g = 0; g < I2C_GUARD; g++) {
        uint32_t fl = I2C0->IF;
        if (fl & (I2C_IF_NACK | I2C_IF_ARBLOST | I2C_IF_BUSERR)) {
            I2C0_CLR->IF = fl;
            I2C0->CMD = I2C_CMD_STOP | I2C_CMD_CLEARPC | I2C_CMD_CLEARTX;
            return false;
        }
        if (fl & I2C_IF_ACK) {
            I2C0_CLR->IF = I2C_IF_ACK;
            return true;
        }
    }
    I2C0->CMD = I2C_CMD_ABORT;
    return false;
}

static bool i2c_wait_stop(void)
{
    for (uint32_t g = 0; g < I2C_GUARD; g++) {
        if (I2C0->IF & I2C_IF_MSTOP) {
            I2C0_CLR->IF = I2C_IF_MSTOP;
            return true;
        }
    }
    I2C0->CMD = I2C_CMD_ABORT;
    return false;
}

static bool i2c_write(const uint8_t *buf, uint32_t len)
{
    I2C0_CLR->IF = 0xFFFFFFFFUL;
    I2C0->CMD = I2C_CMD_START;
    I2C0->TXDATA = NTAG_ADDR_W;
    if (!i2c_wait_ack()) {
        return false;
    }
    for (uint32_t i = 0; i < len; i++) {
        I2C0->TXDATA = buf[i];
        if (!i2c_wait_ack()) {
            return false;
        }
    }
    I2C0->CMD = I2C_CMD_STOP;
    return i2c_wait_stop();
}

static bool i2c_read(uint8_t *buf, uint32_t len)
{
    I2C0_CLR->IF = 0xFFFFFFFFUL;
    I2C0->CMD = I2C_CMD_START;
    I2C0->TXDATA = NTAG_ADDR_R;
    if (!i2c_wait_ack()) {
        return false;
    }
    for (uint32_t i = 0; i < len; i++) {
        bool got = false;
        for (uint32_t g = 0; g < I2C_GUARD; g++) {
            if (I2C0->IF & (I2C_IF_ARBLOST | I2C_IF_BUSERR)) {
                I2C0->CMD = I2C_CMD_ABORT;
                return false;
            }
            if (I2C0->STATUS & I2C_STATUS_RXDATAV) {
                buf[i] = (uint8_t)I2C0->RXDATA;
                got = true;
                break;
            }
        }
        if (!got) {
            I2C0->CMD = I2C_CMD_ABORT;
            return false;
        }
        if (i + 1u < len) {
            I2C0->CMD = I2C_CMD_ACK;
        } else {
            I2C0->CMD = I2C_CMD_NACK | I2C_CMD_STOP;
        }
    }
    return i2c_wait_stop();
}

bool nfc_read_block(uint8_t block, uint8_t data[16])
{
    bool ok = false;
    nfc_open();
    for (uint8_t attempt = 0; attempt < 3u && !ok; attempt++) {
        /* NTAG I2C requires STOP between setting block address and reading */
        if (i2c_write(&block, 1u) && i2c_read(data, 16u)) {
            ok = true;
        } else {
            delay_ms(5);
        }
    }
    nfc_close();
    return ok;
}

bool nfc_write_block(uint8_t block, const uint8_t data[16])
{
    if (block < NFC_FIRST_DATA_BLOCK || block > NFC_LAST_DATA_BLOCK) {
        return false;
    }
    uint8_t pkt[17];
    uint8_t check[16];
    pkt[0] = block;
    for (uint8_t i = 0; i < 16u; i++) {
        pkt[1u + i] = data[i];
    }

    bool ok = false;
    nfc_open();
    for (uint8_t attempt = 0; attempt < 3u && !ok; attempt++) {
        if (i2c_write(pkt, sizeof pkt)) {
            delay_ms(6);
            if (i2c_write(&block, 1u) && i2c_read(check, 16u)) {
                ok = true;
                for (uint8_t i = 0; i < 16u; i++) {
                    if (check[i] != data[i]) {
                        ok = false;
                        break;
                    }
                }
            }
        }
        if (!ok) {
            delay_ms(5);
        }
    }
    nfc_close();
    return ok;
}
