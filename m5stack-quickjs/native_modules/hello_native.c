#include "quickjs.h"
#include "js_display.h"

/* Example native function: fills the framebuffer with an RGB565 color and flushes */
static JSValue native_fill(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    int32_t color = 0;
    if (argc >= 1) {
        JS_ToInt32(ctx, &color, argv[0]);
    }

    uint16_t *fb = js_display_framebuffer();
    int w = js_display_width();
    int h = js_display_height();
    if (fb) {
        int n = w * h;
        for (int i = 0; i < n; i++) {
            fb[i] = (uint16_t)color;
        }
        js_display_hw_flush();
    }
    return JS_NewInt32(ctx, w * h);
}

/* Required entry point called by loadNative(path) */
JSValue js_init_module(JSContext *ctx)
{
    JSValue mod = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, mod, "fill",
                      JS_NewCFunction(ctx, native_fill, "fill", 1));
    return mod;
}
