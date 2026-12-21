#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include "quickjs.h"
#include "esp_timer.h"
#include "js_display.h"
#include "js_neopixel.h"
#include "js_csi.h"

#define SUB_N       JS_CSI_SUBCARRIERS   /* 52 */
#define INV_SUB_N   (1.0f / 52.0f)
#define HIST_LEN    152
#define WF_COLS     152

#define PLOT_X      8
#define PLOT_Y      26
#define PLOT_W      304
#define PLOT_H      178

static float    s_amps[SUB_N];
static float    s_prev[SUB_N];
static float    s_bg[SUB_N];
static float    s_diff[SUB_N];
static uint8_t  s_energy_hist[HIST_LEN];
static uint8_t  s_wf[WF_COLS * SUB_N];
static uint16_t s_wf_pal[256];

static int      s_hist_head = 0;
static int      s_wf_head = 0;
static int      s_rssi = -100;
static int      s_cal_left = 35;
static float    s_cal_acc = 0.0f;
static int      s_cal_cnt = 0;
static float    s_noise_floor = 0.06f;
static float    s_motion = 0.0f;
static bool     s_detected = false;
static bool     s_have_bg = false;
static bool     s_pal_init = false;

static int64_t  s_pps_t0 = 0;
static uint32_t s_pps_c0 = 0;
static int      s_pps = 0;

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static void init_palette(void)
{
    for (int v = 0; v < 256; v++) {
        uint8_t r, g, b;
        if (v < 64) {
            r = 0; g = (uint8_t)(v); b = (uint8_t)(40 + v * 3);
        } else if (v < 140) {
            r = 0; g = (uint8_t)(64 + (v - 64) * 2); b = (uint8_t)(230 - (v - 64) * 2);
        } else if (v < 205) {
            r = (uint8_t)((v - 140) * 3); g = 220; b = 30;
        } else {
            r = 255; g = (uint8_t)(220 - (v - 205) * 4); b = 40;
        }
        s_wf_pal[v] = rgb565(r, g, b);
    }
    s_pal_init = true;
}

static void fill_rect(uint16_t *fb, int dw, int dh,
                      int x, int y, int w, int h, uint16_t col)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > dw) w = dw - x;
    if (y + h > dh) h = dh - y;
    if (w <= 0 || h <= 0) return;
    for (int yy = 0; yy < h; yy++) {
        uint16_t *row = fb + (y + yy) * dw + x;
        for (int xx = 0; xx < w; xx++) row[xx] = col;
    }
}

static void draw_line(uint16_t *fb, int dw, int dh,
                      int x0, int y0, int x1, int y1, uint16_t col)
{
    int dx = x1 - x0; if (dx < 0) dx = -dx;
    int sx = x0 < x1 ? 1 : -1;
    int dy = y1 - y0; if (dy < 0) dy = -dy;
    dy = -dy;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        if ((unsigned)x0 < (unsigned)dw && (unsigned)y0 < (unsigned)dh) {
            fb[y0 * dw + x0] = col;
        }
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void reset_baseline(int cal_frames)
{
    s_cal_left = cal_frames;
    s_cal_acc = 0.0f;
    s_cal_cnt = 0;
    s_noise_floor = 0.05f;
    s_motion = 0.0f;
    s_detected = false;
    s_have_bg = false;
    memset(s_energy_hist, 0, sizeof(s_energy_hist));
    memset(s_wf, 0, sizeof(s_wf));
    memset(s_diff, 0, sizeof(s_diff));
    s_hist_head = 0;
    s_wf_head = 0;
}

static void update_leds(int pct, int cal_left, uint32_t ms_tick)
{
    if (cal_left > 0) {
        int pos = (int)((ms_tick >> 7) % 5);
        for (int i = 0; i < 5; i++) {
            uint8_t v = (i == pos) ? 180 : 12;
            js_np_set_pixel_raw(i, v, (uint8_t)(v >> 1), 0);
            js_np_set_pixel_raw(9 - i, v, (uint8_t)(v >> 1), 0);
        }
        js_np_show_raw();
        return;
    }

    if (!s_detected && pct < 18) {
        for (int i = 0; i < 10; i++) {
            js_np_set_pixel_raw(i, 0, 12, 32);
        }
        js_np_show_raw();
        return;
    }

    float lvl = (float)pct * 0.05f;
    if (lvl > 5.0f) lvl = 5.0f;
    for (int i = 0; i < 5; i++) {
        float on = lvl - (float)i;
        if (on < 0.0f) on = 0.0f;
        if (on > 1.0f) on = 1.0f;
        uint8_t r = 0, g = 0, b = 0;
        if (on > 0.03f) {
            if (s_detected) {
                r = (uint8_t)(on * 255.0f);
                g = (uint8_t)(on * (i < 2 ? 90.0f : 15.0f));
            } else {
                r = (uint8_t)(on * 210.0f);
                g = (uint8_t)(on * 150.0f);
            }
        }
        js_np_set_pixel_raw(i, r, g, b);
        js_np_set_pixel_raw(9 - i, r, g, b);
    }
    js_np_show_raw();
}

static JSValue native_wh_start(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    if (!s_pal_init) init_palette();
    int32_t probe_hz = 25;
    if (argc >= 1) JS_ToInt32(ctx, &probe_hz, argv[0]);
    reset_baseline(35);
    s_pps_t0 = esp_timer_get_time();
    s_pps_c0 = 0;
    s_pps = 0;
    bool ok = js_csi_start_raw(probe_hz);
    return JS_NewBool(ctx, ok);
}

static JSValue native_wh_stop(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    js_csi_stop_raw();
    return JS_TRUE;
}

static JSValue native_wh_calibrate(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    reset_baseline(40);
    return JS_TRUE;
}

static JSValue native_wh_step(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    if (!s_pal_init) init_palette();

    int32_t sens_idx = 1; /* 0=Low, 1=Med, 2=High */
    int32_t view_mode = 0; /* 0=Radar+Subcarriers, 1=Waterfall */
    if (argc >= 1) JS_ToInt32(ctx, &sens_idx, argv[0]);
    if (argc >= 2) JS_ToInt32(ctx, &view_mode, argv[1]);

    uint16_t *fb = js_display_framebuffer();
    int dw = js_display_width();
    int dh = js_display_height();
    if (!fb) return JS_NULL;

    static const float s_sens_gain[3] = { 2.4f, 4.4f, 7.6f };
    float gain = s_sens_gain[(sens_idx >= 0 && sens_idx < 3) ? sens_idx : 1];

    /* Drain all pending CSI frames from ring buffer */
    int sub_n = 0, rssi = s_rssi;
    uint32_t seq = 0;
    int got_frames = 0;

    while (js_csi_pop_amps_raw(s_amps, SUB_N, &sub_n, &rssi, &seq)) {
        got_frames++;
        s_rssi = rssi;

        if (!s_have_bg) {
            memcpy(s_bg, s_amps, sizeof(s_bg));
            memcpy(s_prev, s_amps, sizeof(s_prev));
            s_have_bg = true;
            continue;
        }

        float bg_mad = 0.0f;
        float inst_mad = 0.0f;
        for (int k = 0; k < SUB_N; k++) {
            float d_bg = fabsf(s_amps[k] - s_bg[k]);
            float d_pr = fabsf(s_amps[k] - s_prev[k]);
            if (d_bg > 0.65f) d_bg = 0.65f;
            if (d_pr > 0.65f) d_pr = 0.65f;
            s_diff[k] = d_bg;
            bg_mad += d_bg;
            inst_mad += d_pr;
        }
        bg_mad *= INV_SUB_N;
        inst_mad *= INV_SUB_N;

        float combined = bg_mad * 0.65f + inst_mad * 0.35f;

        if (s_cal_left > 0) {
            for (int k = 0; k < SUB_N; k++) {
                s_bg[k] = s_bg[k] * 0.85f + s_amps[k] * 0.15f;
            }
            s_cal_acc += combined;
            s_cal_cnt++;
            s_cal_left--;
            if (s_cal_left == 0 && s_cal_cnt > 0) {
                float inv_cnt = (s_cal_cnt == 40) ? (1.0f / 40.0f) : (1.0f / 35.0f);
                s_noise_floor = s_cal_acc * inv_cnt * 1.35f;
                if (s_noise_floor < 0.03f) s_noise_floor = 0.03f;
                if (s_noise_floor > 0.22f) s_noise_floor = 0.22f;
            }
        } else {
            /* Slowly adapt empty-room baseline only when quiet */
            if (!s_detected) {
                for (int k = 0; k < SUB_N; k++) {
                    s_bg[k] = s_bg[k] * 0.96f + s_amps[k] * 0.04f;
                }
            }
            float excess = combined - s_noise_floor;
            if (excess < 0.0f) excess = 0.0f;
            float inst_lvl = excess * gain;
            if (inst_lvl > 1.0f) inst_lvl = 1.0f;

            if (inst_lvl >= s_motion) {
                s_motion = s_motion * 0.48f + inst_lvl * 0.52f;
            } else {
                s_motion = s_motion * 0.90f + inst_lvl * 0.10f;
            }
            if (!s_detected && s_motion >= 0.36f) s_detected = true;
            else if (s_detected && s_motion < 0.20f) s_detected = false;
        }

        /* Append waterfall column */
        int wc = s_wf_head;
        for (int k = 0; k < SUB_N; k++) {
            float dv = (s_diff[k] - s_noise_floor * 0.6f) * gain * 255.0f;
            int iv = (int)dv;
            if (iv < 0) iv = 0;
            if (iv > 255) iv = 255;
            s_wf[wc * SUB_N + k] = (uint8_t)iv;
        }
        s_wf_head = (s_wf_head + 1) % WF_COLS;

        memcpy(s_prev, s_amps, sizeof(s_prev));
    }

    if (got_frames == 0 && s_cal_left == 0) {
        s_motion *= 0.93f;
        if (s_detected && s_motion < 0.20f) s_detected = false;
    }

    int pct = (int)(s_motion * 100.0f);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;

    s_energy_hist[s_hist_head] = (uint8_t)pct;
    s_hist_head = (s_hist_head + 1) % HIST_LEN;

    /* Packet rate estimator */
    int64_t now_us = esp_timer_get_time();
    int32_t dt_ms = (int32_t)((now_us - s_pps_t0) >> 10); /* ~ms */
    uint32_t total = js_csi_count_raw();
    if (dt_ms >= 980) {
        int32_t dc = (int32_t)(total - s_pps_c0);
        s_pps = (dc * 1000) / dt_ms;
        s_pps_c0 = total;
        s_pps_t0 = now_us;
    }

    /* Render plot into framebuffer */
    fill_rect(fb, dw, dh, PLOT_X, PLOT_Y, PLOT_W, PLOT_H, 0x0000);

    if (view_mode == 0) {
        /* Top half (y=28..112): 52 OFDM subcarriers (live cyan vs baseline dim green) */
        int sub_base = PLOT_Y + 84;
        int sub_h = 78;
        fill_rect(fb, dw, dh, PLOT_X, PLOT_Y, PLOT_W, 88, rgb565(8, 12, 22));
        uint16_t base_col = rgb565(35, 130, 75);
        uint16_t live_col = s_detected ? rgb565(255, 90, 60) : rgb565(40, 235, 255);

        int px0 = PLOT_X + 4, py0_b = sub_base, py0_l = sub_base;
        for (int k = 0; k < SUB_N; k++) {
            int sx = PLOT_X + 6 + k * 5 + (k >> 1); /* ~290 px wide */
            float bv = s_bg[k] * 0.42f; if (bv > 1.0f) bv = 1.0f;
            float lv = s_prev[k] * 0.42f; if (lv > 1.0f) lv = 1.0f;
            int by = sub_base - (int)(bv * (float)sub_h);
            int ly = sub_base - (int)(lv * (float)sub_h);
            if (k > 0) {
                draw_line(fb, dw, dh, px0, py0_b, sx, by, base_col);
                draw_line(fb, dw, dh, px0, py0_l, sx, ly, live_col);
            }
            px0 = sx; py0_b = by; py0_l = ly;
        }

        /* Bottom half (y=118..202): Rolling motion energy graph + 36% trigger line */
        int gy = PLOT_Y + 92;
        int gh = 84;
        int gbot = gy + gh;
        fill_rect(fb, dw, dh, PLOT_X, gy, PLOT_W, gh, rgb565(10, 14, 24));
        int trig_y = gbot - 30; /* 36% */
        uint16_t trig_col = rgb565(190, 160, 20);
        for (int x = PLOT_X + 2; x < PLOT_X + PLOT_W - 2; x += 6) {
            fb[trig_y * dw + x] = trig_col;
        }

        int prev_x = PLOT_X + 2;
        int prev_y = gbot - 2;
        for (int i = 0; i < HIST_LEN; i++) {
            int idx = (s_hist_head + i) % HIST_LEN;
            int ev = s_energy_hist[idx];
            int sx = PLOT_X + i * 2;
            int bh = (ev * (gh - 6)) / 100;
            int sy = gbot - 2 - bh;
            uint16_t col = (ev >= 36) ? rgb565(255, 55, 45)
                          : (ev >= 20 ? rgb565(255, 190, 30) : rgb565(30, 210, 170));
            uint16_t fillc = (ev >= 36) ? rgb565(110, 18, 18) : rgb565(12, 65, 55);
            if (bh > 2) {
                fill_rect(fb, dw, dh, sx, sy, 2, bh, fillc);
            }
            if (i > 0) draw_line(fb, dw, dh, prev_x, prev_y, sx, sy, col);
            prev_x = sx;
            prev_y = sy;
        }
    } else {
        /* Scrolling 52-subcarrier CSI Deviation Heatmap */
        int row_h = 3; /* 52 * 3 = 156 px */
        int y_off = PLOT_Y + 10;
        for (int c = 0; c < WF_COLS; c++) {
            int src = (s_wf_head + c) % WF_COLS;
            int px = PLOT_X + c * 2;
            for (int k = 0; k < SUB_N; k++) {
                uint16_t col = s_wf_pal[s_wf[src * SUB_N + (SUB_N - 1 - k)]];
                int py = y_off + k * row_h;
                uint16_t *r0 = fb + py * dw + px;
                uint16_t *r1 = r0 + dw;
                uint16_t *r2 = r1 + dw;
                r0[0] = col; r0[1] = col;
                r1[0] = col; r1[1] = col;
                r2[0] = col; r2[1] = col;
            }
        }
    }

    update_leds(pct, s_cal_left, (uint32_t)(now_us >> 10));

    JSValue res = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, res, "frames", JS_NewInt32(ctx, (int32_t)total));
    JS_SetPropertyStr(ctx, res, "pps", JS_NewInt32(ctx, s_pps));
    JS_SetPropertyStr(ctx, res, "rssi", JS_NewInt32(ctx, s_rssi));
    JS_SetPropertyStr(ctx, res, "pct", JS_NewInt32(ctx, pct));
    JS_SetPropertyStr(ctx, res, "detected", JS_NewBool(ctx, s_detected));
    JS_SetPropertyStr(ctx, res, "calLeft", JS_NewInt32(ctx, s_cal_left));
    return res;
}

JSValue js_init_module(JSContext *ctx)
{
    JSValue m = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, m, "start",
                      JS_NewCFunction(ctx, native_wh_start, "start", 1));
    JS_SetPropertyStr(ctx, m, "stop",
                      JS_NewCFunction(ctx, native_wh_stop, "stop", 0));
    JS_SetPropertyStr(ctx, m, "calibrate",
                      JS_NewCFunction(ctx, native_wh_calibrate, "calibrate", 0));
    JS_SetPropertyStr(ctx, m, "step",
                      JS_NewCFunction(ctx, native_wh_step, "step", 2));
    return m;
}
