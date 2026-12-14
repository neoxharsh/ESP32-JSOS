#include <stdint.h>
#include <math.h>
#include "quickjs.h"
#include "esp_timer.h"
#include "js_display.h"
#include "js_neopixel.h"

/*
 * Native C module starter template for ESP32-JSOS.
 * Build with: ../scripts/build_native.sh hello_native.c
 * Load in JS: const mod = loadNative("lib/hello_native.elf");
 */

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static JSValue native_plasma_band(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    int32_t t_ms = 0;
    if (argc >= 1) JS_ToInt32(ctx, &t_ms, argv[0]);

    uint16_t *fb = js_display_framebuffer();
    int w = js_display_width();
    int h = js_display_height();
    if (!fb) return JS_NewInt32(ctx, -1);

    float phase = (float)t_ms * 0.004f;
    for (int y = 32; y < h - 32; y += 2) {
        uint16_t *r0 = fb + y * w;
        uint16_t *r1 = r0 + w;
        for (int x = 0; x < w; x += 2) {
            float v = sinf((float)x * 0.04f + phase) + cosf((float)y * 0.05f - phase);
            uint8_t c = (uint8_t)((v + 2.0f) * 63.0f);
            uint16_t px = rgb565(c, (uint8_t)(255 - c), 180);
            r0[x] = px; r0[x + 1] = px;
            r1[x] = px; r1[x + 1] = px;
        }
    }
    return JS_NewInt32(ctx, 0);
}

static JSValue native_us_now(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    return JS_NewInt32(ctx, (int32_t)(esp_timer_get_time() & 0x7FFFFFFF));
}

JSValue js_init_module(JSContext *ctx)
{
    JSValue mod = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, mod, "drawBand",
                      JS_NewCFunction(ctx, native_plasma_band, "drawBand", 1));
    JS_SetPropertyStr(ctx, mod, "usNow",
                      JS_NewCFunction(ctx, native_us_now, "usNow", 0));
    return mod;
}
