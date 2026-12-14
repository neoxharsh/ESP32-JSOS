/*
 * M5Stack QuickJS OS — Generic I2C master (js_i2c)
 *
 * One shared bus (default: Fire's internal bus / GROVE A, SDA=21, SCL=22)
 * with a generic JS API, plus C helpers used by the sensor modules
 * (imu, mag). See js_i2c.c for the JS API documentation.
 *
 * Implemented on the classic driver/i2c.h driver (proven on Fire hardware
 * by M5Stack's own frameworks).
 */

#ifndef JS_I2C_H
#define JS_I2C_H

#include "quickjs.h"
#include "esp_err.h"

/* Create the default bus (SDA=21, SCL=22, 100 kHz) and log a device scan. */
void js_i2c_hw_init(void);

/* Register the global `i2c` object. */
void js_i2c_init(JSContext *ctx);

/* --- C helpers for other modules (lazy-install the bus) --- */
/* Read `len` bytes starting at register `reg` from 7-bit address `addr`. */
esp_err_t js_i2c_read_regs(uint16_t addr, uint8_t reg, uint8_t *buf, size_t len);
/* Write one byte to a register. */
esp_err_t js_i2c_write_reg(uint16_t addr, uint8_t reg, uint8_t val);
/* Write `len` bytes to consecutive registers starting at `reg`. */
esp_err_t js_i2c_write_burst(uint16_t addr, uint8_t reg, const uint8_t *data, size_t len);

#endif /* JS_I2C_H */
