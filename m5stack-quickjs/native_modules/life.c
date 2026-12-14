#include <stdint.h>
#include <string.h>
#include "quickjs.h"
#include "js_display.h"

#define GW 80
#define GH 60
#define CELL 4

static uint8_t s_grid[2][GW * GH];
static int s_cur = 0;
static uint32_t s_rng = 0xCAFEBABE;

static inline uint32_t xorshift32(void)
{
    uint32_t x = s_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_rng = x;
    return x;
}

static JSValue native_life_seed(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    uint8_t *g = s_grid[s_cur];
    for (int i = 0; i < GW * GH; i++) {
        g[i] = (xorshift32() & 3) == 0 ? 1 : 0;
    }
    return JS_NewInt32(ctx, 0);
}

static JSValue native_life_step(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    uint16_t *fb = js_display_framebuffer();
    int w = js_display_width();
    if (!fb) return JS_NewInt32(ctx, -1);

    uint8_t *cur = s_grid[s_cur];
    uint8_t *nxt = s_grid[1 - s_cur];

    for (int y = 0; y < GH; y++) {
        int ym = (y == 0) ? GH - 1 : y - 1;
        int yp = (y == GH - 1) ? 0 : y + 1;
        for (int x = 0; x < GW; x++) {
            int xm = (x == 0) ? GW - 1 : x - 1;
            int xp = (x == GW - 1) ? 0 : x + 1;
            int n = cur[ym * GW + xm] + cur[ym * GW + x] + cur[ym * GW + xp] +
                    cur[y  * GW + xm]                    + cur[y  * GW + xp] +
                    cur[yp * GW + xm] + cur[yp * GW + x] + cur[yp * GW + xp];
            uint8_t alive = cur[y * GW + x];
            uint8_t next_alive = (n == 3 || (alive && n == 2)) ? 1 : 0;
            nxt[y * GW + x] = next_alive;

            uint16_t c = next_alive ? 0x07E0 : 0x0000;
            int fy = y * CELL;
            int fx = x * CELL;
            for (int dy = 0; dy < CELL; dy++) {
                uint16_t *row = fb + (fy + dy) * w + fx;
                row[0] = c; row[1] = c; row[2] = c; row[3] = c;
            }
        }
    }

    s_cur = 1 - s_cur;
    return JS_NewInt32(ctx, 0);
}

JSValue js_init_module(JSContext *ctx)
{
    JSValue mod = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, mod, "seed", JS_NewCFunction(ctx, native_life_seed, "seed", 0));
    JS_SetPropertyStr(ctx, mod, "step", JS_NewCFunction(ctx, native_life_step, "step", 0));
    return mod;
}
