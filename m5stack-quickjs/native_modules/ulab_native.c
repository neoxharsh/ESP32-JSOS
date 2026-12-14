#include <math.h>
#include <stdint.h>
#include "quickjs.h"

static int get_array_len(JSContext *ctx, JSValueConst arr, uint32_t *len_out)
{
    JSValue len_val = JS_GetPropertyStr(ctx, arr, "length");
    int32_t len = 0;
    if (JS_ToInt32(ctx, &len, len_val) < 0 || len < 0) {
        JS_FreeValue(ctx, len_val);
        return -1;
    }
    JS_FreeValue(ctx, len_val);
    *len_out = (uint32_t)len;
    return 0;
}

static JSValue native_dot(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    if (argc < 2) return JS_ThrowTypeError(ctx, "dot(a, b) requires 2 arrays");
    uint32_t la = 0, lb = 0;
    if (get_array_len(ctx, argv[0], &la) < 0 || get_array_len(ctx, argv[1], &lb) < 0)
        return JS_ThrowTypeError(ctx, "expected arrays");
    uint32_t n = (la < lb) ? la : lb;
    double acc = 0.0;
    for (uint32_t i = 0; i < n; i++) {
        JSValue va = JS_GetPropertyUint32(ctx, argv[0], i);
        JSValue vb = JS_GetPropertyUint32(ctx, argv[1], i);
        double a = 0.0, b = 0.0;
        JS_ToFloat64(ctx, &a, va);
        JS_ToFloat64(ctx, &b, vb);
        JS_FreeValue(ctx, va);
        JS_FreeValue(ctx, vb);
        acc += a * b;
    }
    return JS_NewFloat64(ctx, acc);
}

static JSValue native_sum(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_ThrowTypeError(ctx, "sum(a) requires an array");
    uint32_t n = 0;
    if (get_array_len(ctx, argv[0], &n) < 0)
        return JS_ThrowTypeError(ctx, "expected array");
    double acc = 0.0;
    for (uint32_t i = 0; i < n; i++) {
        JSValue v = JS_GetPropertyUint32(ctx, argv[0], i);
        double x = 0.0;
        JS_ToFloat64(ctx, &x, v);
        JS_FreeValue(ctx, v);
        acc += x;
    }
    return JS_NewFloat64(ctx, acc);
}

static JSValue native_scale(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    if (argc < 2) return JS_ThrowTypeError(ctx, "scale(a, s) requires array and scalar");
    uint32_t n = 0;
    if (get_array_len(ctx, argv[0], &n) < 0)
        return JS_ThrowTypeError(ctx, "expected array");
    double s = 1.0;
    JS_ToFloat64(ctx, &s, argv[1]);

    JSValue out = JS_NewArray(ctx);
    for (uint32_t i = 0; i < n; i++) {
        JSValue v = JS_GetPropertyUint32(ctx, argv[0], i);
        double x = 0.0;
        JS_ToFloat64(ctx, &x, v);
        JS_FreeValue(ctx, v);
        JS_SetPropertyUint32(ctx, out, i, JS_NewFloat64(ctx, x * s));
    }
    return out;
}

JSValue js_init_module(JSContext *ctx)
{
    JSValue mod = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, mod, "dot", JS_NewCFunction(ctx, native_dot, "dot", 2));
    JS_SetPropertyStr(ctx, mod, "sum", JS_NewCFunction(ctx, native_sum, "sum", 1));
    JS_SetPropertyStr(ctx, mod, "scale", JS_NewCFunction(ctx, native_scale, "scale", 2));
    return mod;
}
