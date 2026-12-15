/**
 * @file ina219.c
 * @brief TI INA219 driver over software I2C
 */

#include "i2c_sw.h"
#include "ina219.h"

static uint16_t __xdata last_vbus_mv = 0;

uint8_t ina219_write_reg(uint8_t addr, uint8_t reg, uint16_t val)
{
    uint8_t ok = 1;
    i2c_start();
    if (!i2c_write_byte((uint8_t)(addr << 1))) { ok = 0; goto done; }
    if (!i2c_write_byte(reg))                  { ok = 0; goto done; }
    if (!i2c_write_byte((uint8_t)(val >> 8)))  { ok = 0; goto done; }
    if (!i2c_write_byte((uint8_t)(val & 0xFF))){ ok = 0; goto done; }
done:
    i2c_stop();
    return ok;
}

uint8_t ina219_read_reg(uint8_t addr, uint8_t reg, uint16_t *out)
{
    uint8_t hi, lo;

    i2c_start();
    if (!i2c_write_byte((uint8_t)(addr << 1))) { i2c_stop(); return 0; }
    if (!i2c_write_byte(reg))                  { i2c_stop(); return 0; }

    /* Repeated START + read 2 bytes (MSB first) */
    i2c_start();
    if (!i2c_write_byte((uint8_t)((addr << 1) | 1u))) { i2c_stop(); return 0; }
    hi = i2c_read_byte(1);
    lo = i2c_read_byte(0);
    i2c_stop();

    *out = ((uint16_t)hi << 8) | lo;
    return 1;
}

uint8_t ina219_apply(const ina219_cfg_t __xdata *cfg)
{
    uint16_t reg = 0;
    uint8_t mode = cfg->shunt_only ? INA219_MODE_SHUNT_CONT : INA219_MODE_SHUNT_BUS_CONT;

    if (cfg->brng) {
        reg |= (1u << 13);
    }
    reg |= ((uint16_t)(cfg->pga & 0x03u) << 11);
    reg |= ((uint16_t)(cfg->adc & 0x0Fu) << 7);
    reg |= ((uint16_t)(cfg->adc & 0x0Fu) << 3);
    reg |= (uint16_t)(mode & 0x07u);

    if (!ina219_write_reg(cfg->addr, INA219_REG_CONFIG, reg)) {
        return 0;
    }

    /* Take one initial bus reading so shunt-only mode starts with a valid vbus */
    {
        uint16_t bus_raw = 0;
        if (ina219_read_reg(cfg->addr, INA219_REG_BUS, &bus_raw)) {
            last_vbus_mv = (uint16_t)((bus_raw >> 3) * 4u);
        }
    }
    return 1;
}

uint8_t ina219_check_ready(const ina219_cfg_t __xdata *cfg, uint16_t __xdata *bus_raw_out)
{
    uint16_t bus_raw = 0;
    if (!ina219_read_reg(cfg->addr, INA219_REG_BUS, &bus_raw)) {
        return 0;
    }
    if (bus_raw_out) {
        *bus_raw_out = bus_raw;
    }
    return (bus_raw & 0x0002u) ? 1u : 0u;
}

void ina219_clear_cnvr(const ina219_cfg_t __xdata *cfg)
{
    /* Reading the Power register (0x03) clears INA219's CNVR flag */
    uint16_t dummy;
    ina219_read_reg(cfg->addr, INA219_REG_POWER, &dummy);
}

static uint8_t shunt_saturated(int16_t vshunt_10uv, uint8_t pga)
{
    int16_t limit;

    switch (pga & 0x03u) {
    case INA219_PGA_40MV:  limit = 4000;  break;
    case INA219_PGA_80MV:  limit = 8000;  break;
    case INA219_PGA_160MV: limit = 16000; break;
    default:               limit = 32000; break;
    }
    return (vshunt_10uv >= limit || vshunt_10uv <= -limit) ? 1u : 0u;
}

uint8_t ina219_read_sample(const ina219_cfg_t __xdata *cfg, ina219_sample_t __xdata *out,
                           uint8_t use_cached_bus, uint16_t cached_bus_raw)
{
    static uint16_t __xdata shunt_raw;
    static uint16_t __xdata bus_raw;
    static int16_t  __xdata vshunt;
    static int32_t  __xdata num;
    static int32_t  __xdata cur_ua;
    static int32_t  __xdata vbus_mv;

    shunt_raw = 0;
    bus_raw = cached_bus_raw;

    if (!ina219_read_reg(cfg->addr, INA219_REG_SHUNT, &shunt_raw)) {
        return 0;
    }

    if (!cfg->shunt_only) {
        if (!use_cached_bus) {
            if (!ina219_read_reg(cfg->addr, INA219_REG_BUS, &bus_raw)) {
                return 0;
            }
        }
        out->vbus_mv = (uint16_t)((bus_raw >> 3) * 4u);
        last_vbus_mv = out->vbus_mv;
        out->cnvr = (bus_raw & 0x0002u) ? 1u : 0u;
        out->ovf  = (bus_raw & 0x0001u) ? 1u : 0u;
    } else {
        out->vbus_mv = last_vbus_mv;
        out->cnvr = use_cached_bus ? ((bus_raw & 0x0002u) ? 1u : 0u) : 1u;
        out->ovf  = 0;
    }

    vshunt = (int16_t)shunt_raw;
    if (shunt_saturated(vshunt, cfg->pga)) {
        out->ovf = 1;
    }
    vshunt = (int16_t)(vshunt - cfg->shunt_offset);
    out->vshunt_10uv = vshunt;

    /* I(uA) = (vshunt_10uv * 10 uV) / (shunt_mohm * 1e-3 Ohm)
     *       = (vshunt_10uv * 10000) / shunt_mohm
     * With vshunt in [-32768..32767], vshunt * 10000 fits in signed int32_t (+/- 3.27e8). */
    num = (int32_t)vshunt * 10000L;
    if (cfg->shunt_mohm == 0) {
        cur_ua = 0;
    } else {
        int32_t half = (int32_t)(cfg->shunt_mohm >> 1);
        if (num >= 0) {
            cur_ua = (num + half) / (int32_t)cfg->shunt_mohm;
        } else {
            cur_ua = (num - half) / (int32_t)cfg->shunt_mohm;
        }
    }
    out->current_ua = cur_ua;

    /* P(uW) = V(mV) * I(uA) / 1000.
     * Avoid 32-bit overflow when |I| > 60 mA at 32 V by splitting (cur_ua / 1000) and remainder. */
    vbus_mv = (int32_t)out->vbus_mv;
    out->power_uw = (cur_ua / 1000L) * vbus_mv + ((cur_ua % 1000L) * vbus_mv) / 1000L;

    return 1;
}
