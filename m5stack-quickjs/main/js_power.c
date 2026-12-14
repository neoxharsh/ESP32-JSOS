/*
 * M5Stack QuickJS OS — Power / battery via IP5306 (see js_power.h)
 * Register map: M5Stack's IIC_IP5306_REG manual + M5Stack Power library.
 */

#include <string.h>
#include <stdbool.h>
#include "esp_log.h"

#include "js_power.h"
#include "js_i2c.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-power";

#define IP5306_ADDR        0x75
#define IP5306_REG_READ0   0x70   /* bit3 = charging */
#define IP5306_REG_READ1   0x71   /* bit3 = charge full */
#define IP5306_REG_READ2   0x72
#define IP5306_REG_LEVEL   0x78   /* [7:4] = coarse level index */

#define IP5306_CHARGING_BIT  0x08
#define IP5306_FULL_BIT      0x08

/* M5Stack Power::getBatteryLevel() mapping (0x78 & 0xF0). */
static int ip5306_level_from_raw(uint8_t raw)
{
    switch (raw & 0xF0) {
        case 0x00: return 100;
        case 0x80: return 75;
        case 0xC0: return 50;
        case 0xE0: return 25;
        default:   return 0;
    }
}

/* Read one IP5306 register; returns false on I2C failure. */
static bool ip5306_read(uint8_t reg, uint8_t *val)
{
    return js_i2c_read_regs(IP5306_ADDR, reg, val, 1) == ESP_OK;
}

static JSValue js_power_status(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    uint8_t r0 = 0, r1 = 0, r2 = 0, rl = 0;
    bool ok0 = ip5306_read(IP5306_REG_READ0, &r0);
    bool ok1 = ip5306_read(IP5306_REG_READ1, &r1);
    bool ok2 = ip5306_read(IP5306_REG_READ2, &r2);
    bool okl = ip5306_read(IP5306_REG_LEVEL, &rl);

    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "ok", JS_NewBool(ctx, ok0 || ok1 || ok2 || okl));
    JS_SetPropertyStr(ctx, obj, "level",
        JS_NewInt32(ctx, okl ? ip5306_level_from_raw(rl) : -1));
    JS_SetPropertyStr(ctx, obj, "charging",
        JS_NewBool(ctx, ok0 && (r0 & IP5306_CHARGING_BIT) != 0));
    JS_SetPropertyStr(ctx, obj, "full",
        JS_NewBool(ctx, ok1 && (r1 & IP5306_FULL_BIT) != 0));
    JS_SetPropertyStr(ctx, obj, "raw0", JS_NewInt32(ctx, r0));
    JS_SetPropertyStr(ctx, obj, "raw1", JS_NewInt32(ctx, r1));
    JS_SetPropertyStr(ctx, obj, "raw2", JS_NewInt32(ctx, r2));
    JS_SetPropertyStr(ctx, obj, "rawLevel", JS_NewInt32(ctx, rl));
    return obj;
}

int js_power_battery_level(void)
{
    uint8_t rl = 0;
    if (!ip5306_read(IP5306_REG_LEVEL, &rl)) return -1;
    return ip5306_level_from_raw(rl);
}

bool js_power_charging(void)
{
    uint8_t r0 = 0;
    if (!ip5306_read(IP5306_REG_READ0, &r0)) return false;
    return (r0 & IP5306_CHARGING_BIT) != 0;
}

static JSValue js_power_level(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewInt32(ctx, js_power_battery_level());
}

static JSValue js_power_is_charging(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewBool(ctx, js_power_charging());
}

static JSValue js_power_is_full(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    uint8_t r1 = 0;
    if (!ip5306_read(IP5306_REG_READ1, &r1)) return JS_FALSE;
    return JS_NewBool(ctx, (r1 & IP5306_FULL_BIT) != 0);
}

void js_power_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("status",      0, js_power_status),
        JS_CFUNC_DEF("level",       0, js_power_level),
        JS_CFUNC_DEF("isCharging",  0, js_power_is_charging),
        JS_CFUNC_DEF("isFull",      0, js_power_is_full),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "power", obj);
    ESP_LOGI(TAG, "power module registered (IP5306 @ 0x%02X)", IP5306_ADDR);
}