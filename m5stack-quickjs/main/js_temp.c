/*
 * M5Stack QuickJS OS — internal temperature sensor (js_temp)
 *
 * STATUS: NOT AVAILABLE on the classic ESP32 (this Fire's ESP32-D0WDQ6).
 *
 * Why: IDF 5.3 gates BOTH temperature-sensor drivers behind
 * CONFIG_SOC_TEMP_SENSOR_SUPPORTED (esp_driver_tsens/temperature_sensor.c
 * and driver/deprecated/rtc_temperature_legacy.c) — and the classic ESP32
 * does not define that capability (its SAR ADC has no internal temp
 * channel; the sensor exists only on C3/C2/C6/H2-class chips). The hall
 * sensor situation is similar (registers exist, no readout path).
 *
 * The module is kept as a stub so apps/web UI degrade gracefully:
 *   temp.read()  -> throws "not supported on this ESP32 variant"
 *   /api/sys    -> "temp": null  (web Device tab shows "CPU ?")
 *
 * If a future board swap brings a C-series chip, restore the real
 * implementation here (esp_driver_tsens: temperature_sensor_install /
 * _read / _uninstall).
 */

#include <math.h>
#include "esp_log.h"

#include "js_temp.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-temp";

float js_temp_read_c(void)
{
    /* Not available on classic ESP32 — see header comment. */
    return NAN;
}

/* temp.read() -> float degrees C (throws: unsupported on this chip) */
static JSValue js_temp_read(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_ThrowTypeError(ctx,
        "temp: no temperature sensor on this ESP32 variant (D0WDQ6)");
}

void js_temp_init_js(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);
    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("read", 0, js_temp_read),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));
    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "temp", obj);
    ESP_LOGI(TAG, "temp module registered (stub — unsupported on classic ESP32)");
}
