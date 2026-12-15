/**
 * @file ccx.h
 * @brief SPI access to the TI CC1101 / CC2500 transceivers (same SPI interface, same register
 *        map for 0x00..0x3F), see SWRS061 (CC1101) and SWRS040 (CC2500)
 */

#ifndef CCX_H
#define CCX_H

#include <stdbool.h>
#include <stdint.h>
#include "hardware/spi.h"

/* configuration registers */
#define CCX_IOCFG2      0x00
#define CCX_IOCFG1      0x01
#define CCX_IOCFG0      0x02
#define CCX_FIFOTHR     0x03
#define CCX_SYNC1       0x04
#define CCX_SYNC0       0x05
#define CCX_PKTLEN      0x06
#define CCX_PKTCTRL1    0x07
#define CCX_PKTCTRL0    0x08
#define CCX_ADDR        0x09
#define CCX_CHANNR      0x0A
#define CCX_FSCTRL1     0x0B
#define CCX_FSCTRL0     0x0C
#define CCX_FREQ2       0x0D
#define CCX_FREQ1       0x0E
#define CCX_FREQ0       0x0F
#define CCX_MDMCFG4     0x10
#define CCX_MDMCFG3     0x11
#define CCX_MDMCFG2     0x12
#define CCX_MDMCFG1     0x13
#define CCX_MDMCFG0     0x14
#define CCX_DEVIATN     0x15
#define CCX_MCSM2       0x16
#define CCX_MCSM1       0x17
#define CCX_MCSM0       0x18
#define CCX_FOCCFG      0x19
#define CCX_BSCFG       0x1A
#define CCX_AGCCTRL2    0x1B
#define CCX_AGCCTRL1    0x1C
#define CCX_AGCCTRL0    0x1D
#define CCX_WORCTRL     0x20
#define CCX_FREND1      0x21
#define CCX_FREND0      0x22
#define CCX_FSCAL3      0x23
#define CCX_FSCAL2      0x24
#define CCX_FSCAL1      0x25
#define CCX_FSCAL0      0x26
#define CCX_FSTEST      0x29
#define CCX_TEST2       0x2C
#define CCX_TEST1       0x2D
#define CCX_TEST0       0x2E

/* status registers (read with the burst bit set) */
#define CCX_PARTNUM     0x30
#define CCX_VERSION     0x31
#define CCX_LQI         0x33
#define CCX_RSSI        0x34
#define CCX_MARCSTATE   0x35
#define CCX_TXBYTES     0x3A
#define CCX_RXBYTES     0x3B

#define CCX_PATABLE     0x3E
#define CCX_FIFO        0x3F

/* command strobes */
#define CCX_SRES        0x30
#define CCX_SCAL        0x33
#define CCX_SRX         0x34
#define CCX_STX         0x35
#define CCX_SIDLE       0x36
#define CCX_SFRX        0x3A
#define CCX_SFTX        0x3B
#define CCX_SNOP        0x3D

/* MARCSTATE values */
#define CCX_MS_IDLE     0x01
#define CCX_MS_RX       0x0D
#define CCX_MS_RXOVF    0x11
#define CCX_MS_TX       0x13
#define CCX_MS_TXUNF    0x16

#define CCX_FIFO_LEN    64

typedef struct {
    spi_inst_t *spi;
    uint8_t sck, mosi, miso, cs;
} ccx_t;

/* SPI pins and the bus. Call once before anything else. */
void ccx_bus_init(const ccx_t *c, unsigned hz);

/* Manual power-on reset (SWRS061 19.1.2). Returns false when the chip never answered
 * (MISO stuck high: not wired, no power). */
bool ccx_reset(const ccx_t *c);

uint8_t ccx_strobe(const ccx_t *c, uint8_t cmd);
void ccx_write(const ccx_t *c, uint8_t addr, uint8_t value);
uint8_t ccx_read(const ccx_t *c, uint8_t addr);
void ccx_write_burst(const ccx_t *c, uint8_t addr, const uint8_t *data, unsigned n);
void ccx_read_burst(const ccx_t *c, uint8_t addr, uint8_t *data, unsigned n);

/* A status register, read until two reads agree (errata: SPI read synchronisation issue
 * for RXBYTES / TXBYTES / MARCSTATE while the radio updates them). */
uint8_t ccx_status(const ccx_t *c, uint8_t addr);

/* Writes {register, value} pairs. */
void ccx_write_table(const ccx_t *c, const uint8_t (*table)[2], unsigned n);

/* SIDLE and wait (up to 5 ms) for MARCSTATE IDLE. */
void ccx_idle(const ccx_t *c);

/* From IDLE: SCAL and wait for it to finish (~0.72 ms). Ends in IDLE. For radios run with
 * MCSM0 FS_AUTOCAL = 0, so that starting RX or TX skips the calibration. */
void ccx_calibrate(const ccx_t *c);

#endif /* CCX_H */
