/**
 * @file i2c_sw.h
 * @brief Open-drain bit-banged I2C master for CH552T (P1.6 SDA, P1.7 SCL)
 */

#ifndef I2C_SW_H
#define I2C_SW_H

#include "ch552.h"

void i2c_init(void);
void i2c_start(void);
void i2c_stop(void);
uint8_t i2c_write_byte(uint8_t b);      /* returns 1 on ACK, 0 on NACK */
uint8_t i2c_read_byte(uint8_t ack);     /* ack=1 sends ACK, ack=0 sends NACK */
uint8_t i2c_probe(uint8_t addr7);       /* returns 1 if device ACKs 7-bit address */

#endif /* I2C_SW_H */
