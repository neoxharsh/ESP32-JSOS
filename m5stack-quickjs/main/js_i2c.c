/*
 * M5Stack QuickJS OS — Generic I2C master (js_i2c)
 *
 * Uses the classic (driver/i2c.h) I2C driver — the same one M5Stack's own
 * Arduino/MicroPython frameworks use on the Fire, proven on this hardware.
 * (The new esp_driver_i2c master was tried first but no onboard device
 * acknowledged with it; the classic driver is the safe choice here.)
 *
 * One shared bus (default: Fire's internal bus / GROVE A, SDA=21 SCL=22)
 * with a generic JS API + C helpers for the sensor modules (imu, mag).
 *
 *   i2c.setup(sda, scl, freqHz?)   reconfigure the bus
 *   i2c.scan()                     -> [addr, ...] of acknowledged addresses
 *   i2c.read8(addr, reg)           -> value (throws on NACK/timeout)
 *   i2c.write8(addr, reg, val)
 *   i2c.read16(addr, reg)          -> 16-bit big-endian value
 *   i2c.write16(addr, reg, val)
 *   i2c.readBytes(addr, reg, len)  -> [b0, b1, ...]
 *   i2c.writeBytes(addr, reg, [b0, b1, ...])
 *
 * Addresses are 7-bit (as printed by i2c.scan()).
 */

#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "driver/i2c.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "js_i2c.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-i2c";

#define JS_I2C_DEF_SDA   21   /* Fire internal bus / GROVE A */
#define JS_I2C_DEF_SCL   22
#define JS_I2C_DEF_FREQ  100000
#define JS_I2C_PORT      I2C_NUM_0
#define JS_I2C_XFER_MS   50

static int s_sda = JS_I2C_DEF_SDA;
static int s_scl = JS_I2C_DEF_SCL;
static uint32_t s_freq = JS_I2C_DEF_FREQ;
static bool s_installed = false;

static bool js_i2c_install(void)
{
    if (s_installed) return true;

    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = s_sda,
        .scl_io_num = s_scl,
        .sda_pullup_en = true,
        .scl_pullup_en = true,
        .master.clk_speed = s_freq,
        .clk_flags = 0,
    };
    if (i2c_param_config(JS_I2C_PORT, &conf) != ESP_OK) {
        ESP_LOGE(TAG, "i2c_param_config failed");
        return false;
    }
    if (i2c_driver_install(JS_I2C_PORT, I2C_MODE_MASTER, 0, 0, 0) != ESP_OK) {
        ESP_LOGE(TAG, "i2c_driver_install failed");
        return false;
    }
    s_installed = true;
    ESP_LOGI(TAG, "bus up: SDA=%d SCL=%d @ %u Hz", s_sda, s_scl, (unsigned)s_freq);
    return true;
}

/* --- core transactions (7-bit addresses) --- */

/* Probe one address: returns true if it ACKs its write address. */
static bool js_i2c_probe(uint16_t addr7)
{
    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (uint8_t)(addr7 << 1), true /* check ACK */);
    i2c_master_stop(cmd);
    esp_err_t err = i2c_master_cmd_begin(JS_I2C_PORT, cmd, pdMS_TO_TICKS(20));
    i2c_cmd_link_delete(cmd);
    return err == ESP_OK;
}

esp_err_t js_i2c_read_regs(uint16_t addr7, uint8_t reg, uint8_t *buf, size_t len)
{
    if (!js_i2c_install()) return ESP_ERR_INVALID_STATE;
    if (len == 0) return ESP_OK;

    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (uint8_t)(addr7 << 1), true);        /* addr + W */
    i2c_master_write_byte(cmd, reg, true);                          /* reg */
    i2c_master_start(cmd);                                          /* repeated */
    i2c_master_write_byte(cmd, (uint8_t)(addr7 << 1) | 1, true);    /* addr + R */
    if (len > 1) {
        i2c_master_read(cmd, buf, len - 1, I2C_MASTER_ACK);
        i2c_master_read(cmd, buf + len - 1, 1, I2C_MASTER_NACK);
    } else {
        i2c_master_read(cmd, buf, 1, I2C_MASTER_NACK);
    }
    i2c_master_stop(cmd);
    esp_err_t err = i2c_master_cmd_begin(JS_I2C_PORT, cmd, pdMS_TO_TICKS(JS_I2C_XFER_MS));
    i2c_cmd_link_delete(cmd);
    return err;
}

esp_err_t js_i2c_write_reg(uint16_t addr7, uint8_t reg, uint8_t val)
{
    if (!js_i2c_install()) return ESP_ERR_INVALID_STATE;

    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (uint8_t)(addr7 << 1), true);
    i2c_master_write_byte(cmd, reg, true);
    i2c_master_write_byte(cmd, val, true);
    i2c_master_stop(cmd);
    esp_err_t err = i2c_master_cmd_begin(JS_I2C_PORT, cmd, pdMS_TO_TICKS(JS_I2C_XFER_MS));
    i2c_cmd_link_delete(cmd);
    return err;
}

/* Write `data` (len bytes) to consecutive registers starting at `reg`. */
esp_err_t js_i2c_write_burst(uint16_t addr7, uint8_t reg, const uint8_t *data, size_t len)
{
    if (!js_i2c_install()) return ESP_ERR_INVALID_STATE;

    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (uint8_t)(addr7 << 1), true);
    i2c_master_write_byte(cmd, reg, true);
    i2c_master_write(cmd, data, len, true);
    i2c_master_stop(cmd);
    esp_err_t err = i2c_master_cmd_begin(JS_I2C_PORT, cmd, pdMS_TO_TICKS(JS_I2C_XFER_MS));
    i2c_cmd_link_delete(cmd);
    return err;
}

/* ------------------------------------------------------------------ */
/* Boot scan: log which addresses acknowledge on the bus              */
/* ------------------------------------------------------------------ */

void js_i2c_hw_init(void)
{
    if (!js_i2c_install()) return;

    ESP_LOGI(TAG, "scanning bus for devices...");
    int found = 0;
    char line[160];
    int off = 0;
    for (uint16_t a = 0x03; a <= 0x77; a++) {
        if (js_i2c_probe(a)) {
            found++;
            if (off < (int)sizeof(line) - 8) {
                off += snprintf(line + off, sizeof(line) - off, "0x%02X ", a);
            }
        }
    }
    if (found == 0) {
        ESP_LOGW(TAG, "scan: no devices acknowledged");
    } else {
        ESP_LOGI(TAG, "scan: %d device(s): %s", found, line);
    }
}

/* ------------------------------------------------------------------ */
/* JS bindings                                                         */
/* ------------------------------------------------------------------ */

static JSValue js_i2c_setup(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int sda, scl;
    int freq = (int)JS_I2C_DEF_FREQ;
    if (argc < 2 || JS_ToInt32(ctx, &sda, argv[0]) || JS_ToInt32(ctx, &scl, argv[1]))
        return JS_ThrowTypeError(ctx, "i2c.setup(sda, scl, freqHz?)");
    if (argc >= 3) JS_ToInt32(ctx, &freq, argv[2]);

    if (s_installed) {
        i2c_driver_delete(JS_I2C_PORT);
        s_installed = false;
    }
    s_sda = sda;
    s_scl = scl;
    s_freq = (freq > 0) ? (uint32_t)freq : JS_I2C_DEF_FREQ;
    return js_i2c_install() ? JS_TRUE : JS_FALSE;
}

static JSValue js_i2c_scan(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!js_i2c_install()) return JS_NULL;
    JSValue arr = JS_NewArray(ctx);
    uint32_t idx = 0;
    for (uint16_t a = 0x03; a <= 0x77; a++) {
        if (js_i2c_probe(a)) {
            JS_SetPropertyUint32(ctx, arr, idx++, JS_NewInt32(ctx, a));
        }
    }
    return arr;
}

static JSValue js_i2c_read8(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int addr, reg;
    if (argc < 2 || JS_ToInt32(ctx, &addr, argv[0]) || JS_ToInt32(ctx, &reg, argv[1]))
        return JS_ThrowTypeError(ctx, "i2c.read8(addr, reg)");
    uint8_t v = 0;
    if (js_i2c_read_regs((uint16_t)addr, (uint8_t)reg, &v, 1) != ESP_OK)
        return JS_ThrowTypeError(ctx, "read failed (NACK?)");
    return JS_NewInt32(ctx, v);
}

static JSValue js_i2c_write8(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int addr, reg, val;
    if (argc < 3 || JS_ToInt32(ctx, &addr, argv[0]) || JS_ToInt32(ctx, &reg, argv[1]) ||
        JS_ToInt32(ctx, &val, argv[2]))
        return JS_ThrowTypeError(ctx, "i2c.write8(addr, reg, value)");
    if (js_i2c_write_reg((uint16_t)addr, (uint8_t)reg, (uint8_t)val) != ESP_OK)
        return JS_ThrowTypeError(ctx, "write failed");
    return JS_TRUE;
}

static JSValue js_i2c_read16(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int addr, reg;
    if (argc < 2 || JS_ToInt32(ctx, &addr, argv[0]) || JS_ToInt32(ctx, &reg, argv[1]))
        return JS_ThrowTypeError(ctx, "i2c.read16(addr, reg)");
    uint8_t b[2] = {0};
    if (js_i2c_read_regs((uint16_t)addr, (uint8_t)reg, b, 2) != ESP_OK)
        return JS_ThrowTypeError(ctx, "read failed (NACK?)");
    return JS_NewInt32(ctx, (int16_t)((b[0] << 8) | b[1]));
}

static JSValue js_i2c_write16(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int addr, reg, val;
    if (argc < 3 || JS_ToInt32(ctx, &addr, argv[0]) || JS_ToInt32(ctx, &reg, argv[1]) ||
        JS_ToInt32(ctx, &val, argv[2]))
        return JS_ThrowTypeError(ctx, "i2c.write16(addr, reg, value)");
    uint8_t b[2] = { (uint8_t)(val >> 8), (uint8_t)val };
    if (js_i2c_write_burst((uint16_t)addr, (uint8_t)reg, b, 2) != ESP_OK)
        return JS_ThrowTypeError(ctx, "write failed");
    return JS_TRUE;
}

static JSValue js_i2c_read_bytes(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int addr, reg, len;
    if (argc < 3 || JS_ToInt32(ctx, &addr, argv[0]) || JS_ToInt32(ctx, &reg, argv[1]) ||
        JS_ToInt32(ctx, &len, argv[2]) || len < 0 || len > 512)
        return JS_ThrowTypeError(ctx, "i2c.readBytes(addr, reg, len)");
    uint8_t buf[512];
    if (js_i2c_read_regs((uint16_t)addr, (uint8_t)reg, buf, (size_t)len) != ESP_OK)
        return JS_ThrowTypeError(ctx, "read failed (NACK?)");
    JSValue arr = JS_NewArray(ctx);
    for (int i = 0; i < len; i++) {
        JS_SetPropertyUint32(ctx, arr, (uint32_t)i, JS_NewInt32(ctx, buf[i]));
    }
    return arr;
}

static JSValue js_i2c_write_bytes(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    /* i2c.writeBytes(addr, reg, [b0, b1, ...]) */
    if (argc < 3 || !JS_IsArray(ctx, argv[2]))
        return JS_ThrowTypeError(ctx, "i2c.writeBytes(addr, reg, [bytes])");
    int addr, reg;
    if (JS_ToInt32(ctx, &addr, argv[0]) || JS_ToInt32(ctx, &reg, argv[1]))
        return JS_ThrowTypeError(ctx, "i2c.writeBytes(addr, reg, [bytes])");

    JSValue lenv = JS_GetPropertyStr(ctx, argv[2], "length");
    int len = 0;
    JS_ToInt32(ctx, &len, lenv);
    JS_FreeValue(ctx, lenv);
    if (len < 0 || len > 63) return JS_ThrowTypeError(ctx, "writeBytes: len 0..63");

    uint8_t buf[64];
    for (int i = 0; i < len; i++) {
        JSValue v = JS_GetPropertyUint32(ctx, argv[2], (uint32_t)i);
        int b = 0;
        JS_ToInt32(ctx, &b, v);
        JS_FreeValue(ctx, v);
        buf[i] = (uint8_t)b;
    }
    if (js_i2c_write_burst((uint16_t)addr, (uint8_t)reg, buf, (size_t)len) != ESP_OK)
        return JS_ThrowTypeError(ctx, "write failed");
    return JS_TRUE;
}

void js_i2c_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("setup",      3, js_i2c_setup),
        JS_CFUNC_DEF("scan",       0, js_i2c_scan),
        JS_CFUNC_DEF("read8",      2, js_i2c_read8),
        JS_CFUNC_DEF("write8",     3, js_i2c_write8),
        JS_CFUNC_DEF("read16",     2, js_i2c_read16),
        JS_CFUNC_DEF("write16",    3, js_i2c_write16),
        JS_CFUNC_DEF("readBytes",  3, js_i2c_read_bytes),
        JS_CFUNC_DEF("writeBytes", 3, js_i2c_write_bytes),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "i2c", obj);
}
