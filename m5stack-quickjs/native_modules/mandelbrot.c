#include <stdint.h>
#include "quickjs.h"
#include "js_display.h"

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

/* render(cx_u = -500000, cy_u = 0, scale_u = 3200000, maxIter = 64) — micro-units (1e-6) */
static JSValue native_mandelbrot_render(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv)
{
    int32_t cx_u = -500000, cy_u = 0, scale_u = 3200000, max_iter = 64;

    if (argc >= 1) JS_ToInt32(ctx, &cx_u, argv[0]);
    if (argc >= 2) JS_ToInt32(ctx, &cy_u, argv[1]);
    if (argc >= 3) JS_ToInt32(ctx, &scale_u, argv[2]);
    if (argc >= 4) JS_ToInt32(ctx, &max_iter, argv[3]);
    if (max_iter < 1) max_iter = 1;
    if (max_iter > 256) max_iter = 256;

    uint16_t *fb = js_display_framebuffer();
    int w = js_display_width();
    int h = js_display_height();
    if (!fb) return JS_NewInt32(ctx, -1);

    float cx = (float)cx_u * 1e-6f;
    float cy = (float)cy_u * 1e-6f;
    float scale = (float)scale_u * 1e-6f;
    float dx = scale * (1.0f / 320.0f);
    float dy = (scale * 0.75f) * (1.0f / 240.0f);
    float x0_start = cx - 0.5f * scale;
    float y0_start = cy - 0.5f * (scale * 0.75f);
    float inv_max = (float)(65536 / max_iter) * (1.0f / 65536.0f);

    for (int py = 0; py < h; py++) {
        float y0 = y0_start + (float)py * dy;
        uint16_t *row = fb + py * w;
        for (int px = 0; px < w; px++) {
            float x0 = x0_start + (float)px * dx;
            float x = 0.0f, y = 0.0f, x2 = 0.0f, y2 = 0.0f;
            int iter = 0;
            while (x2 + y2 <= 4.0f && iter < max_iter) {
                y = 2.0f * x * y + y0;
                x = x2 - y2 + x0;
                x2 = x * x;
                y2 = y * y;
                iter++;
            }
            if (iter == max_iter) {
                row[px] = 0x0000;
            } else {
                float t = (float)iter * inv_max;
                float omt = 1.0f - t;
                uint8_t r = (uint8_t)(9.0f * omt * t * t * t * 255.0f);
                uint8_t g = (uint8_t)(15.0f * omt * omt * t * t * 255.0f);
                uint8_t b = (uint8_t)(8.5f * omt * omt * omt * t * 255.0f);
                row[px] = rgb565(r, g, b);
            }
        }
    }

    js_display_hw_flush();
    return JS_NewInt32(ctx, 0);
}

JSValue js_init_module(JSContext *ctx)
{
    JSValue mod = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, mod, "render",
                      JS_NewCFunction(ctx, native_mandelbrot_render, "render", 4));
    return mod;
}
