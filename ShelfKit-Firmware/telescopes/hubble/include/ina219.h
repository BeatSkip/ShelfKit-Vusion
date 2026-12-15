/**
 * @file ina219.h
 * @brief TI INA219 high-side current / bus voltage monitor driver
 *
 * Reads the native Shunt Voltage (10 uV/LSB) and Bus Voltage (4 mV/LSB) registers
 * directly, avoiding INA219 calibration-register quantization so any shunt resistor
 * value (0.1 Ohm, 1 Ohm, 10 Ohm, etc.) works at full ADC resolution.
 */

#ifndef INA219_H
#define INA219_H

#include "ch552.h"

/* INA219 register addresses */
#define INA219_REG_CONFIG   0x00
#define INA219_REG_SHUNT    0x01
#define INA219_REG_BUS      0x02
#define INA219_REG_POWER    0x03
#define INA219_REG_CURRENT  0x04
#define INA219_REG_CALIB    0x05

/* Bus voltage range (BRNG) */
#define INA219_BRNG_16V     0u
#define INA219_BRNG_32V     1u

/* Shunt PGA gain (PG): LSB is always 10 uV; PG sets full-scale range */
#define INA219_PGA_40MV     0u      /* +/- 40 mV  (gain /1) */
#define INA219_PGA_80MV     1u      /* +/- 80 mV  (gain /2) */
#define INA219_PGA_160MV    2u      /* +/- 160 mV (gain /4) */
#define INA219_PGA_320MV    3u      /* +/- 320 mV (gain /8) */

/* ADC resolution / averaging (BADC & SADC) */
#define INA219_ADC_9BIT     0x0u    /* 84 us */
#define INA219_ADC_10BIT    0x1u    /* 148 us */
#define INA219_ADC_11BIT    0x2u    /* 276 us */
#define INA219_ADC_12BIT    0x3u    /* 532 us */
#define INA219_ADC_AVG2     0x9u    /* 1.06 ms */
#define INA219_ADC_AVG4     0xAu    /* 2.13 ms */
#define INA219_ADC_AVG8     0xBu    /* 4.26 ms */
#define INA219_ADC_AVG16    0xCu    /* 8.51 ms */
#define INA219_ADC_AVG32    0xDu    /* 17.02 ms */
#define INA219_ADC_AVG64    0xEu    /* 34.05 ms */
#define INA219_ADC_AVG128   0xFu    /* 68.10 ms */

/* Operating mode (MODE) */
#define INA219_MODE_SHUNT_CONT      0x5u
#define INA219_MODE_SHUNT_BUS_CONT  0x7u

typedef struct {
    uint8_t  addr;          /* 7-bit I2C address (0x40..0x4F) */
    uint8_t  brng;          /* INA219_BRNG_16V or INA219_BRNG_32V */
    uint8_t  pga;           /* INA219_PGA_40MV..INA219_PGA_320MV */
    uint8_t  adc;           /* INA219_ADC_* applied to both BADC and SADC */
    uint8_t  shunt_only;    /* 0 = shunt+bus continuous, 1 = shunt-only fast mode */
    uint32_t shunt_mohm;    /* shunt resistor in milliohms (e.g. 100 = 0.1 Ohm) */
    int16_t  shunt_offset;  /* zero-current shunt offset in 10 uV units (subtracted) */
} ina219_cfg_t;

typedef struct {
    uint16_t vbus_mv;       /* bus voltage in millivolts (4 mV resolution) */
    int16_t  vshunt_10uv;   /* signed shunt voltage in 10 uV units */
    int32_t  current_ua;    /* signed current in microamps */
    int32_t  power_uw;      /* signed power in microwatts */
    uint8_t  cnvr;          /* 1 if INA219 CNVR (conversion ready) bit was set */
    uint8_t  ovf;           /* 1 if hardware OVF or shunt ADC reached PGA full scale */
} ina219_sample_t;

uint8_t ina219_write_reg(uint8_t addr, uint8_t reg, uint16_t val);
uint8_t ina219_read_reg(uint8_t addr, uint8_t reg, uint16_t *out);

uint8_t ina219_apply(const ina219_cfg_t __xdata *cfg);
uint8_t ina219_check_ready(const ina219_cfg_t __xdata *cfg, uint16_t __xdata *bus_raw_out);
uint8_t ina219_read_sample(const ina219_cfg_t __xdata *cfg, ina219_sample_t __xdata *out,
                           uint8_t use_cached_bus, uint16_t cached_bus_raw);
void    ina219_clear_cnvr(const ina219_cfg_t __xdata *cfg);

#endif /* INA219_H */
