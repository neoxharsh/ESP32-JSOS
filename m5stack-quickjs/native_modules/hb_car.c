#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include "quickjs.h"
#include "js_display.h"
#include "js_imu.h"
#include "js_ble.h"

#define RAD2DEG       57.2957795f
#define DEADZONE_DEG  3.5f
#define MAX_TILT_DEG  24.0f
#define INV_TILT_SPAN (1.0f / (MAX_TILT_DEG - DEADZONE_DEG))
#define LP_ALPHA      0.35f
#define ACCEL_RATE    480.0f
#define DECEL_RATE    700.0f

static float s_zero_pitch = 0.0f;
static float s_zero_roll  = 0.0f;
static bool  s_wheel_mode = false; /* true if zeroed upright (>45 deg), else flat/roll */
static float s_lp1_p = 0.0f, s_lp2_p = 0.0f;
static float s_lp1_r = 0.0f, s_lp2_r = 0.0f;
static float s_smooth_thr = 0.0f;
static float s_smooth_str = 0.0f;

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float wrap_deg(float a) {
    while (a > 180.0f) a -= 360.0f;
    while (a < -180.0f) a += 360.0f;
    return a;
}

static uint8_t axis_to_byte(int v) {
    if (v < -100) v = -100;
    if (v > 100)  v = 100;
    if (v == 0) return 0x80;
    if (v > 0)  return (uint8_t)(0x80 + (v * 127 + 50) / 100);
    return (uint8_t)(0x80 - ((-v) * 127 + 50) / 100);
}

static float map_tilt_deg(float deg) {
    float mag = fabsf(deg);
    if (mag <= DEADZONE_DEG) return 0.0f;
    float u = (mag - DEADZONE_DEG) * INV_TILT_SPAN;
    if (u > 1.0f) u = 1.0f;
    float curved = 0.65f * u + 0.35f * (u * u * u);
    return (deg < 0.0f ? -100.0f : 100.0f) * curved;
}

static float slew_step(float cur, float target, float dt) {
    float diff = target - cur;
    bool toward_zero = (fabsf(target) < fabsf(cur)) || ((target * cur) < 0.0f);
    float rate = toward_zero ? DECEL_RATE : ACCEL_RATE;
    float max_d = rate * dt;
    if (fabsf(diff) <= max_d) return target;
    return cur + (diff > 0.0f ? max_d : -max_d);
}

static void read_angles(float *pitch, float *roll) {
    float ax = 0, ay = 0, az = 1;
    js_imu_read_raw(&ax, &ay, &az, NULL, NULL, NULL, NULL);
    *pitch = atan2f(ay, az) * RAD2DEG;
    /* Compensate steering for forward/back pitch so steering gain stays constant:
     * flat-to-45 deg grip uses roll around Y (scaled by |az|);
     * upright (>45 deg) wheel grip uses wheel twist around Z (scaled by |ay|).
     * Clamping denominator >= 0.25f and using fabsf() prevents gimbal spikes & sign flips. */
    float denom = s_wheel_mode ? fabsf(ay) : fabsf(az);
    if (denom < 0.25f) denom = 0.25f;
    *roll = atan2f(ax, denom) * RAD2DEG;
}

static void draw_bar_fb(int x, int y, int w, int h, int val, uint16_t color) {
    uint16_t *fb = js_display_framebuffer();
    int fbw = js_display_width();
    if (!fb) return;

    uint16_t bg = 0x2104;
    uint16_t white = 0xFFFF;

    for (int row = 0; row < h; row++) {
        uint16_t *dst = fb + (y + row) * fbw + x;
        for (int col = 0; col < w; col++) dst[col] = bg;
    }
    int mid = w >> 1;
    int px = (val * mid) / 100;
    if (px > 0) {
        if (px > mid - 1) px = mid - 1;
        for (int row = 2; row < h - 2; row++) {
            uint16_t *dst = fb + (y + row) * fbw + x + mid + 1;
            for (int col = 0; col < px; col++) dst[col] = color;
        }
    } else if (px < 0) {
        int n = -px;
        if (n > mid) n = mid;
        for (int row = 2; row < h - 2; row++) {
            uint16_t *dst = fb + (y + row) * fbw + x + mid - n;
            for (int col = 0; col < n; col++) dst[col] = color;
        }
    }
    for (int row = 0; row < h; row++) {
        fb[(y + row) * fbw + x + mid] = white;
    }
}

/* hb_car.zero() -> [zeroPitch, zeroRoll] */
static JSValue js_hb_zero(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    float sumAy = 0, sumAz = 0;
    for (int i = 0; i < 8; i++) {
        float ax = 0, ay = 0, az = 1;
        js_imu_read_raw(&ax, &ay, &az, NULL, NULL, NULL, NULL);
        sumAy += ay;
        sumAz += az;
    }
    s_wheel_mode = fabsf(sumAy) > fabsf(sumAz);

    float refP = 0, refR = 0, sumP = 0, sumR = 0;
    read_angles(&refP, &refR);
    for (int i = 0; i < 16; i++) {
        float p = 0, r = 0;
        read_angles(&p, &r);
        sumP += refP + wrap_deg(p - refP);
        sumR += refR + wrap_deg(r - refR);
    }
    s_zero_pitch = wrap_deg(sumP * 0.0625f);
    s_zero_roll  = wrap_deg(sumR * 0.0625f);
    s_lp1_p = s_lp2_p = 0.0f;
    s_lp1_r = s_lp2_r = 0.0f;
    s_smooth_thr = s_smooth_str = 0.0f;

    JSValue arr = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, arr, 0, JS_NewInt32(ctx, (int)roundf(s_zero_pitch)));
    JS_SetPropertyUint32(ctx, arr, 1, JS_NewInt32(ctx, (int)roundf(s_zero_roll)));
    return arr;
}

/* hb_car.resetSmooth() */
static JSValue js_hb_reset_smooth(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    s_smooth_thr = 0.0f;
    s_smooth_str = 0.0f;
    return JS_NewBool(ctx, 1);
}

/*
 * hb_car.step(dtMs, imuMode, driving, btnThr, btnStr, speed, lightField, thrSign, strSign, sendBle)
 * Returns [outThr, outStr, previewThr, previewStr]
 */
static JSValue js_hb_step(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    int32_t dt_ms = 16, imu_mode = 1, driving = 0, btn_thr = 0, btn_str = 0;
    int32_t speed = 60, light = 1, thr_sign = -1, str_sign = -1, send_ble = 0;

    if (argc < 10) return JS_ThrowTypeError(ctx, "hb_car.step requires 10 args");
    JS_ToInt32(ctx, &dt_ms, argv[0]);
    JS_ToInt32(ctx, &imu_mode, argv[1]);
    JS_ToInt32(ctx, &driving, argv[2]);
    JS_ToInt32(ctx, &btn_thr, argv[3]);
    JS_ToInt32(ctx, &btn_str, argv[4]);
    JS_ToInt32(ctx, &speed, argv[5]);
    JS_ToInt32(ctx, &light, argv[6]);
    JS_ToInt32(ctx, &thr_sign, argv[7]);
    JS_ToInt32(ctx, &str_sign, argv[8]);
    JS_ToInt32(ctx, &send_ble, argv[9]);

    if (dt_ms < 4) dt_ms = 4;
    if (dt_ms > 50) dt_ms = 50;
    float dt = dt_ms * 0.001f;

    float tgt_thr = (float)btn_thr;
    float tgt_str = (float)btn_str;

    if (imu_mode) {
        float p = 0, r = 0;
        read_angles(&p, &r);
        float dp = wrap_deg(p - s_zero_pitch);
        float dr = wrap_deg(r - s_zero_roll);

        s_lp1_p += LP_ALPHA * (dp - s_lp1_p);
        s_lp2_p += LP_ALPHA * (s_lp1_p - s_lp2_p);
        s_lp1_r += LP_ALPHA * (dr - s_lp1_r);
        s_lp2_r += LP_ALPHA * (s_lp1_r - s_lp2_r);

        float fp = clampf(s_lp2_p, -135.0f, 135.0f);
        float fr = clampf(s_lp2_r, -135.0f, 135.0f);

        tgt_thr = (float)thr_sign * map_tilt_deg(fp);
        tgt_str = (float)str_sign * map_tilt_deg(fr);
    }

    s_smooth_thr = slew_step(s_smooth_thr, tgt_thr, dt);
    s_smooth_str = slew_step(s_smooth_str, tgt_str, dt);

    int prev_thr = (int)roundf(s_smooth_thr);
    int prev_str = (int)roundf(s_smooth_str);
    int out_thr = driving ? prev_thr : 0;
    int out_str = driving ? prev_str : 0;

    if (send_ble && js_ble_gatt_ready()) {
        if (speed < 1) speed = 1;
        if (speed > 127) speed = 127;
        uint8_t pkt[10];
        pkt[0] = 0xAA;
        pkt[1] = 0x55;
        pkt[2] = axis_to_byte(out_thr);
        pkt[3] = (uint8_t)speed;
        pkt[4] = axis_to_byte(out_str);
        pkt[5] = 0x40;
        pkt[6] = light ? 0x01 : 0x00;
        pkt[7] = 0x00;
        pkt[8] = 0x00;
        uint32_t sum = 0;
        for (int i = 0; i < 9; i++) sum += pkt[i];
        pkt[9] = (uint8_t)(sum & 0xFF);
        js_ble_write_raw("ae01", pkt, 10, true);
    }

    int disp_thr = driving ? out_thr : prev_thr;
    int disp_str = driving ? out_str : prev_str;
    if (argc >= 11) {
        int32_t do_draw = 0;
        JS_ToInt32(ctx, &do_draw, argv[10]);
        if (do_draw) {
            draw_bar_fb(10, 120, 300, 18, disp_thr, driving ? 0x07E0 : 0x7BEF);
            draw_bar_fb(10, 162, 300, 18, disp_str, driving ? 0x07FF : 0x7BEF);
        }
    }

    JSValue arr = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, arr, 0, JS_NewInt32(ctx, out_thr));
    JS_SetPropertyUint32(ctx, arr, 1, JS_NewInt32(ctx, out_str));
    JS_SetPropertyUint32(ctx, arr, 2, JS_NewInt32(ctx, prev_thr));
    JS_SetPropertyUint32(ctx, arr, 3, JS_NewInt32(ctx, prev_str));
    return arr;
}

/* hb_car.drawBars(thr, str, driving) */
static JSValue js_hb_draw_bars(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    int32_t thr = 0, str = 0, drv = 0;
    if (argc >= 3) {
        JS_ToInt32(ctx, &thr, argv[0]);
        JS_ToInt32(ctx, &str, argv[1]);
        JS_ToInt32(ctx, &drv, argv[2]);
    }
    draw_bar_fb(10, 120, 300, 18, thr, drv ? 0x07E0 : 0x7BEF);
    draw_bar_fb(10, 162, 300, 18, str, drv ? 0x07FF : 0x7BEF);
    return JS_NewBool(ctx, 1);
}

JSValue js_init_module(JSContext *ctx) {
    JSValue mod = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, mod, "zero",
        JS_NewCFunction2(ctx, js_hb_zero, "zero", 0, JS_CFUNC_generic, 0));
    JS_SetPropertyStr(ctx, mod, "resetSmooth",
        JS_NewCFunction2(ctx, js_hb_reset_smooth, "resetSmooth", 0, JS_CFUNC_generic, 0));
    JS_SetPropertyStr(ctx, mod, "step",
        JS_NewCFunction2(ctx, js_hb_step, "step", 10, JS_CFUNC_generic, 0));
    JS_SetPropertyStr(ctx, mod, "drawBars",
        JS_NewCFunction2(ctx, js_hb_draw_bars, "drawBars", 3, JS_CFUNC_generic, 0));
    return mod;
}
