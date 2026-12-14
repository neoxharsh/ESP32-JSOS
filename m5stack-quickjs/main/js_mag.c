/*
 * M5Stack QuickJS OS — 3-axis magnetometer BMM150 (see js_mag.h)
 *
 * Follows the Bosch BMM150 SensorAPI (bmm150.c v2.0.0) exactly:
 *   1. Power control bit (reg 0x4B bit0) = 1   (suspend -> sleep/active)
 *   2. Wait 3 ms (BMM150_START_UP_TIME), check chip ID (reg 0x40 == 0x32)
 *   3. Op mode register 0x4C = 0x00: normal mode (opmode bits[2:1] = 00),
 *      ODR 10 Hz (data-rate bits[5:3] = 000), no self-test
 *   4. "Regular" preset repetitions: REP_XY (0x51) = 4, REP_Z (0x52) = 7
 *
 * Data registers 0x42..0x47: X/Y are 13-bit ((int8)msb << 5 | (lsb&0xF8)>>3),
 * Z is 15-bit ((int8)msb << 7 | (lsb&0xFE)>>1) — raw counts, uncompensated.
 *
 * Register 0x48 bit0 = data-ready: set when a fresh conversion completed.
 * mag.status() exposes it (plus the live register values) so apps can tell
 * whether the sensor is actually converting.
 *
 * NOTE (M5Stack docs): the BMM150 is affected by stray magnetic fields —
 * the Fire's own speaker magnet sits close by; keep other magnets away and
 * subtract resting offsets (tare) for precise headings.
 */

#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "js_mag.h"
#include "js_i2c.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-mag";

#define BMM150_ADDR_DEF        0x10
#define BMM150_REG_CHIP_ID     0x40
#define BMM150_CHIP_ID_VAL     0x32
#define BMM150_REG_DATA_XLSB   0x42
#define BMM150_REG_DATA_RDY    0x48   /* bit0 = data ready */
#define BMM150_REG_POWER       0x4B   /* bit0 = power control */
#define BMM150_REG_OP_MODE     0x4C   /* [2:1] opmode, [5:3] ODR */
#define BMM150_REG_REP_XY      0x51
#define BMM150_REG_REP_Z       0x52

static int s_addr = 0;

static JSValue js_mag_setup(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int addr = BMM150_ADDR_DEF;
    if (argc >= 1 && JS_ToInt32(ctx, &addr, argv[0]))
        return JS_ThrowTypeError(ctx, "mag.setup(addr?)");

    /* 1. Wake from suspend: power control bit = 1 (Bosch POWER_CNTRL_ENABLE).
     *    Write 0x01 directly instead of read-modify-write: a glitched read
     *    (0xFF) would accidentally trigger the soft-reset bits (0x82). */
    if (js_i2c_write_reg((uint16_t)addr, BMM150_REG_POWER, 0x01) != ESP_OK) {
        ESP_LOGE(TAG, "no ACK at 0x%02X", addr);
        return JS_FALSE;
    }
    vTaskDelay(pdMS_TO_TICKS(10) + 1);   /* >= 10 ms (> 3 ms Bosch start-up even at 100 Hz tick) */

    /* 2. Identify. */
    uint8_t id = 0;
    if (js_i2c_read_regs((uint16_t)addr, BMM150_REG_CHIP_ID, &id, 1) != ESP_OK) {
        ESP_LOGE(TAG, "chip ID read failed at 0x%02X", addr);
        return JS_FALSE;
    }
    if (id != BMM150_CHIP_ID_VAL) {
        ESP_LOGE(TAG, "bad chip ID 0x%02X at 0x%02X (want 0x32)", id, addr);
        return JS_FALSE;
    }

    /* 3. Normal mode, 10 Hz ODR, no self-test (explicit write, no RMW). */
    if (js_i2c_write_reg((uint16_t)addr, BMM150_REG_OP_MODE, 0x00) != ESP_OK)
        return JS_FALSE;

    /* 4. Bosch "regular" preset: nXY = 1+2*4 = 9, nZ = 1+7 = 8 repetitions. */
    js_i2c_write_reg((uint16_t)addr, BMM150_REG_REP_XY, 0x04);
    js_i2c_write_reg((uint16_t)addr, BMM150_REG_REP_Z,  0x07);

    s_addr = addr;

    /* Verify + log the live register state (diagnostics). */
    uint8_t st[3] = {0};
    if (js_i2c_read_regs((uint16_t)addr, BMM150_REG_OP_MODE, st, 3) == ESP_OK) {
        ESP_LOGI(TAG, "BMM150 ready at 0x%02X: opmode=0x%02X repXY=0x%02X repZ=0x%02X",
                 addr, st[0], st[1], st[2]);
    } else {
        ESP_LOGI(TAG, "BMM150 ready at 0x%02X", addr);
    }
    return JS_TRUE;
}

static JSValue js_mag_whoami(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_addr) return JS_NewInt32(ctx, -1);
    uint8_t id = 0;
    if (js_i2c_read_regs((uint16_t)s_addr, BMM150_REG_CHIP_ID, &id, 1) != ESP_OK)
        return JS_NewInt32(ctx, -1);
    return JS_NewInt32(ctx, id);
}

/* Read the 6 data registers; returns ESP_OK and fills x/y/z raw counts. */
static esp_err_t mag_read_raw(int16_t *x, int16_t *y, int16_t *z)
{
    uint8_t b[6];
    if (js_i2c_read_regs((uint16_t)s_addr, BMM150_REG_DATA_XLSB, b, sizeof(b)) != ESP_OK) {
        /* Fallback: per-axis 2-byte reads (burst read failed). */
        uint8_t p[2];
        if (js_i2c_read_regs((uint16_t)s_addr, BMM150_REG_DATA_XLSB, p, 2) != ESP_OK)
            return ESP_FAIL;
        *x = (int16_t)(((int8_t)p[1] << 5) | ((p[0] & 0xF8) >> 3));
        if (js_i2c_read_regs((uint16_t)s_addr, BMM150_REG_DATA_XLSB + 2, p, 2) != ESP_OK)
            return ESP_FAIL;
        *y = (int16_t)(((int8_t)p[1] << 5) | ((p[0] & 0xF8) >> 3));
        if (js_i2c_read_regs((uint16_t)s_addr, BMM150_REG_DATA_XLSB + 4, p, 2) != ESP_OK)
            return ESP_FAIL;
        *z = (int16_t)(((int8_t)p[1] << 7) | ((p[0] & 0xFE) >> 1));
        return ESP_OK;
    }
    *x = (int16_t)(((int8_t)b[1] << 5) | ((b[0] & 0xF8) >> 3));
    *y = (int16_t)(((int8_t)b[3] << 5) | ((b[2] & 0xF8) >> 3));
    *z = (int16_t)(((int8_t)b[5] << 7) | ((b[4] & 0xFE) >> 1));
    return ESP_OK;
}

bool js_mag_read_raw(int16_t *x, int16_t *y, int16_t *z)
{
    if (!s_addr || !x || !y || !z) return false;
    return mag_read_raw(x, y, z) == ESP_OK;
}

static JSValue js_mag_read(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_addr) return JS_ThrowTypeError(ctx, "mag not initialized — call mag.setup()");

    int16_t x, y, z;
    if (mag_read_raw(&x, &y, &z) != ESP_OK)
        return JS_ThrowTypeError(ctx, "mag read failed");

    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "x", JS_NewInt32(ctx, x));
    JS_SetPropertyStr(ctx, obj, "y", JS_NewInt32(ctx, y));
    JS_SetPropertyStr(ctx, obj, "z", JS_NewInt32(ctx, z));
    return obj;
}

/* mag.status() -> {chipId, powerBit, opMode, drdy, repXY, repZ, addr}
 * drdy=1 means a fresh conversion is available (sensor is converting). */
static JSValue js_mag_status(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "addr", JS_NewInt32(ctx, s_addr));
    if (!s_addr) {
        JS_SetPropertyStr(ctx, obj, "chipId", JS_NewInt32(ctx, -1));
        return obj;
    }
    uint8_t id = 0, rdy = 0, pwr = 0, op = 0, rxy = 0, rz = 0;
    if (js_i2c_read_regs((uint16_t)s_addr, BMM150_REG_CHIP_ID, &id, 1) == ESP_OK)
        JS_SetPropertyStr(ctx, obj, "chipId", JS_NewInt32(ctx, id));
    if (js_i2c_read_regs((uint16_t)s_addr, BMM150_REG_DATA_RDY, &rdy, 1) == ESP_OK)
        JS_SetPropertyStr(ctx, obj, "drdy", JS_NewBool(ctx, (rdy & 0x01) != 0));
    if (js_i2c_read_regs((uint16_t)s_addr, BMM150_REG_POWER, &pwr, 1) == ESP_OK)
        JS_SetPropertyStr(ctx, obj, "powerBit", JS_NewBool(ctx, (pwr & 0x01) != 0));
    if (js_i2c_read_regs((uint16_t)s_addr, BMM150_REG_OP_MODE, &op, 1) == ESP_OK)
        JS_SetPropertyStr(ctx, obj, "opMode", JS_NewInt32(ctx, op));
    if (js_i2c_read_regs((uint16_t)s_addr, BMM150_REG_REP_XY, &rxy, 1) == ESP_OK)
        JS_SetPropertyStr(ctx, obj, "repXY", JS_NewInt32(ctx, rxy));
    if (js_i2c_read_regs((uint16_t)s_addr, BMM150_REG_REP_Z, &rz, 1) == ESP_OK)
        JS_SetPropertyStr(ctx, obj, "repZ", JS_NewInt32(ctx, rz));
    return obj;
}

void js_mag_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("setup",  1, js_mag_setup),
        JS_CFUNC_DEF("read",   0, js_mag_read),
        JS_CFUNC_DEF("whoami", 0, js_mag_whoami),
        JS_CFUNC_DEF("status", 0, js_mag_status),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "mag", obj);
}