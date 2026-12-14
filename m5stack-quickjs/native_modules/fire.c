#include <stdint.h>
#include <string.h>
#include "quickjs.h"
#include "js_display.h"

#define FW 160
#define FH 120

static uint8_t s_heat[FW * FH];
static uint16_t s_pal[256];
static int s_pal_init = 0;
static uint32_t s_rng = 0x12345678;

static inline uint32_t xorshift32(void)
{
    uint32_t x = s_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_rng = x;
    return x;
}

static void init_palette(void)
{
    for (int v = 0; v < 256; v++) {
        uint8_t r, g, b;
        if (v < 85) {
            r = (uint8_t)(v * 3); g = 0; b = 0;
        } else if (v < 170) {
            r = 255; g = (uint8_t)((v - 85) * 3); b = 0;
        } else {
            r = 255; g = 255; b = (uint8_t)((v - 170) * 3);
        }
        s_pal[v] = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    }
    s_pal_init = 1;
}

static JSValue native_fire_step(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    uint16_t *fb = js_display_framebuffer();
    int w = js_display_width();
    if (!fb) return JS_NewInt32(ctx, -1);
    if (!s_pal_init) init_palette();

    /* Seed bottom row */
    uint8_t *bottom = s_heat + (FH - 1) * FW;
    for (int x = 0; x < FW; x++) {
        bottom[x] = (uint8_t)(160 + (xorshift32() % 96));
    }

    /* Propagate heat upward & 2x2 scale into framebuffer */
    for (int y = 0; y < FH - 1; y++) {
        uint8_t *dst = s_heat + y * FW;
        uint8_t *src = s_heat + (y + 1) * FW;
        uint8_t *src2 = (y + 2 < FH) ? (s_heat + (y + 2) * FW) : src;
        uint16_t *fb0 = fb + (y * 2) * w;
        uint16_t *fb1 = fb0 + w;
        for (int x = 0; x < FW; x++) {
            int xl = (x > 0) ? x - 1 : 0;
            int xr = (x < FW - 1) ? x + 1 : FW - 1;
            int sum = src[xl] + src[x] + src[xr] + src2[x];
            int val = (sum >> 2) - (int)(xorshift32() & 3);
            if (val < 0) val = 0;
            dst[x] = (uint8_t)val;
            uint16_t c = s_pal[val];
            int fx = x * 2;
            fb0[fx] = c; fb0[fx + 1] = c;
            fb1[fx] = c; fb1[fx + 1] = c;
        }
    }

    return JS_NewInt32(ctx, 0);
}

JSValue js_init_module(JSContext *ctx)
{
    JSValue mod = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, mod, "step",
                      JS_NewCFunction(ctx, native_fire_step, "step", 0));
    return mod;
}
