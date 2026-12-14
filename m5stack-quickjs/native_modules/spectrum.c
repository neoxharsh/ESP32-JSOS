#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include "quickjs.h"
#include "js_display.h"
#include "js_audio.h"
#include "js_neopixel.h"

int64_t esp_timer_get_time(void);

#define FFT_N       128
#define FFT_LOG2    7
#define HALF_N      64
#define NUM_BANDS   24
#define WF_COLS     152

#define PLOT_X      8
#define PLOT_Y      26
#define PLOT_W      304
#define PLOT_H      180

#define INV_FFT_N   (1.0f / 128.0f)
#define INV_4095    (1.0f / 4095.0f)
#define TWO_PI_F    6.28318530718f

static float    s_re[FFT_N];
static float    s_im[FFT_N];
static float    s_win[FFT_N];
static float    s_cos[HALF_N];
static float    s_sin[HALF_N];
static int16_t  s_raw[FFT_N];
static float    s_bands[NUM_BANDS];
static float    s_peaks[NUM_BANDS];
static uint8_t  s_peak_hold[NUM_BANDS];
static uint8_t  s_wf[WF_COLS * NUM_BANDS];
static uint16_t s_wf_pal[256];

static int      s_sample_hz = 8000;
static int      s_step_us   = 125;
static int      s_wf_head   = 0;
static float    s_agc_scale = 1.0f;
static float    s_db_smooth = 35.0f;
static bool     s_inited    = false;

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static void init_tables(void)
{
    for (int i = 0; i < FFT_N; i++) {
        float phase = TWO_PI_F * (float)i * (1.0f / (float)(FFT_N - 1));
        s_win[i] = 0.5f * (1.0f - cosf(phase));
    }
    for (int k = 0; k < HALF_N; k++) {
        float ang = TWO_PI_F * (float)k * INV_FFT_N;
        s_cos[k] = cosf(ang);
        s_sin[k] = sinf(ang);
    }
    for (int v = 0; v < 256; v++) {
        uint8_t r, g, b;
        if (v < 64) {
            r = 0; g = 0; b = (uint8_t)(v * 4);
        } else if (v < 128) {
            r = 0; g = (uint8_t)((v - 64) * 4); b = 255;
        } else if (v < 192) {
            r = (uint8_t)((v - 128) * 4); g = 255; b = (uint8_t)(255 - (v - 128) * 4);
        } else {
            r = 255; g = (uint8_t)(255 - (v - 192) * 3); b = (uint8_t)((v - 192) * 2);
        }
        s_wf_pal[v] = rgb565(r, g, b);
    }
    memset(s_bands, 0, sizeof(s_bands));
    memset(s_peaks, 0, sizeof(s_peaks));
    memset(s_peak_hold, 0, sizeof(s_peak_hold));
    memset(s_wf, 0, sizeof(s_wf));
    s_agc_scale = 1.0f;
    s_db_smooth = 35.0f;
    s_wf_head = 0;
    s_inited = true;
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

/* 128-point Radix-2 DIT FFT (bit-reversed input -> frequency bins) */
static void fft_128(void)
{
    int j = 0;
    for (int i = 0; i < FFT_N; i++) {
        if (i < j) {
            float tr = s_re[i]; s_re[i] = s_re[j]; s_re[j] = tr;
            float ti = s_im[i]; s_im[i] = s_im[j]; s_im[j] = ti;
        }
        int m = HALF_N;
        while (m >= 1 && j >= m) {
            j -= m;
            m >>= 1;
        }
        j += m;
    }

    for (int stage = 1; stage <= FFT_LOG2; stage++) {
        int m = 1 << stage;
        int half_m = m >> 1;
        int step = 1 << (FFT_LOG2 - stage);
        for (int k = 0; k < FFT_N; k += m) {
            int tw = 0;
            for (int p = 0; p < half_m; p++) {
                float wr = s_cos[tw];
                float wi = -s_sin[tw];
                tw += step;
                int i1 = k + p;
                int i2 = i1 + half_m;
                float tr = wr * s_re[i2] - wi * s_im[i2];
                float ti = wr * s_im[i2] + wi * s_re[i2];
                s_re[i2] = s_re[i1] - tr;
                s_im[i2] = s_im[i1] - ti;
                s_re[i1] = s_re[i1] + tr;
                s_im[i1] = s_im[i1] + ti;
            }
        }
    }
}

/* Logarithmic bin mapping from bins 1..63 -> 24 bands */
static const uint8_t s_band_lo[NUM_BANDS] = {
     1,  2,  3,  4,  5,  6,  7,  8,
     9, 10, 11, 13, 15, 17, 19, 22,
    25, 29, 33, 38, 43, 49, 55, 60
};
static const uint8_t s_band_hi[NUM_BANDS] = {
     1,  2,  3,  4,  5,  6,  7,  8,
     9, 10, 12, 14, 16, 18, 21, 24,
    28, 32, 37, 42, 48, 54, 59, 63
};
static const float s_band_inv_w[NUM_BANDS] = {
    1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
    1.0f, 1.0f, 0.5f, 0.5f, 0.5f, 0.5f, 1.0f/3.0f, 1.0f/3.0f,
    0.25f, 0.25f, 0.2f, 0.2f, 1.0f/6.0f, 1.0f/6.0f, 0.2f, 0.25f
};

static uint16_t bar_color_for_y(int frac_0_to_100)
{
    if (frac_0_to_100 > 82) return rgb565(255, 50, 70);
    if (frac_0_to_100 > 58) return rgb565(255, 180, 20);
    if (frac_0_to_100 > 30) return rgb565(90, 245, 70);
    return rgb565(20, 210, 170);
}

static void update_neopixels(float vu01)
{
    if (vu01 < 0.0f) vu01 = 0.0f;
    if (vu01 > 1.0f) vu01 = 1.0f;
    float lvl = vu01 * 5.0f;

    for (int i = 0; i < 5; i++) {
        float on = lvl - (float)i;
        if (on < 0.0f) on = 0.0f;
        if (on > 1.0f) on = 1.0f;
        uint8_t r = 0, g = 0, b = 0;
        if (on > 0.02f) {
            if (i <= 2) {
                g = (uint8_t)(on * 220.0f);
                b = (uint8_t)(on * 60.0f);
            } else if (i == 3) {
                r = (uint8_t)(on * 240.0f);
                g = (uint8_t)(on * 140.0f);
            } else {
                r = (uint8_t)(on * 255.0f);
                g = (uint8_t)(on * 25.0f);
            }
        }
        js_np_set_pixel_raw(i, r, g, b);       /* Right: 0..4 bottom->top */
        js_np_set_pixel_raw(9 - i, r, g, b);   /* Left:  9..5 bottom->top */
    }
    js_np_show_raw();
}

static JSValue native_spec_init(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    int32_t hz = 8000;
    if (argc >= 1 && !JS_ToInt32(ctx, &hz, argv[0])) {
        if (hz < 4000) hz = 4000;
        if (hz > 12000) hz = 12000;
    }
    s_sample_hz = hz;
    s_step_us = 1000000 / hz;
    init_tables();
    return JS_TRUE;
}

static JSValue native_spec_reset_peaks(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv)
{
    memset(s_peaks, 0, sizeof(s_peaks));
    memset(s_peak_hold, 0, sizeof(s_peak_hold));
    return JS_TRUE;
}

static JSValue native_spec_step(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    if (!s_inited) init_tables();

    int32_t mode = 0, gain_idx = 3, frozen = 0;
    if (argc >= 1) JS_ToInt32(ctx, &mode, argv[0]);
    if (argc >= 2) JS_ToInt32(ctx, &gain_idx, argv[1]);
    if (argc >= 3) JS_ToInt32(ctx, &frozen, argv[2]);

    uint16_t *fb = js_display_framebuffer();
    int dw = js_display_width();
    int dh = js_display_height();
    if (!fb) return JS_NULL;

    float rms_norm = 0.0f;
    float db_val = s_db_smooth;
    int   peak_bin = 1;

    if (!frozen) {
        /* 1. Capture 128 ADC samples paced with esp_timer_get_time() */
        int64_t next_t = esp_timer_get_time();
        int32_t sum = 0;
        for (int i = 0; i < FFT_N; i++) {
            int raw = js_audio_mic_read_raw();
            if (raw < 0) raw = 2048;
            s_raw[i] = (int16_t)raw;
            sum += raw;
            next_t += s_step_us;
            int64_t now = esp_timer_get_time();
            if (now < next_t) {
                while (esp_timer_get_time() < next_t) {}
            } else if ((int32_t)(now - next_t) > s_step_us * 4) {
                next_t = now;
            }
        }

        /* 2. Remove DC offset, compute RMS, apply Hanning window */
        float mean = (float)sum * INV_FFT_N;
        float sq_sum = 0.0f;
        for (int i = 0; i < FFT_N; i++) {
            float centered = ((float)s_raw[i] - mean) * INV_4095;
            sq_sum += centered * centered;
            s_raw[i] = (int16_t)((float)s_raw[i] - mean);
            s_re[i] = centered * s_win[i];
            s_im[i] = 0.0f;
        }
        rms_norm = sqrtf(sq_sum * INV_FFT_N);
        float db_inst = 32.0f + 20.0f * (logf(rms_norm + 0.00025f) * 0.43429448f) + 64.0f;
        if (db_inst < 30.0f) db_inst = 30.0f;
        if (db_inst > 105.0f) db_inst = 105.0f;
        s_db_smooth = s_db_smooth * 0.72f + db_inst * 0.28f;
        db_val = s_db_smooth;

        /* 3. FFT */
        fft_128();

        /* 4. Magnitude per bin & peak frequency */
        float mag[HALF_N];
        float max_bin_v = 0.0f;
        for (int k = 1; k < HALF_N; k++) {
            float m = sqrtf(s_re[k] * s_re[k] + s_im[k] * s_im[k]) * 0.03125f;
            mag[k] = m;
            if (m > max_bin_v) {
                max_bin_v = m;
                peak_bin = k;
            }
        }

        /* Gain selection: 0=x1, 1=x2, 2=x4, 3=Auto AGC (smooth multiplicative follower, zero float '/') */
        float gain = 1.8f;
        if (gain_idx == 1) gain = 3.8f;
        else if (gain_idx == 2) gain = 8.0f;
        else if (gain_idx == 3) {
            float scaled_peak = max_bin_v * s_agc_scale;
            if (scaled_peak > 0.85f) {
                s_agc_scale *= 0.86f;
            } else if (scaled_peak < 0.42f) {
                s_agc_scale *= 1.08f;
            }
            if (s_agc_scale < 1.2f) s_agc_scale = 1.2f;
            if (s_agc_scale > 10.0f) s_agc_scale = 10.0f;
            gain = s_agc_scale;
        }

        /* 5. Map onto 24 smoothed spectrum bands & waterfall */
        int wf_col = s_wf_head;
        for (int b = 0; b < NUM_BANDS; b++) {
            float acc = 0.0f;
            for (int k = s_band_lo[b]; k <= s_band_hi[b]; k++) {
                acc += mag[k];
            }
            float raw_v = acc * s_band_inv_w[b] * gain;
            /* Light perceptual log compression without float division */
            float v = logf(1.0f + raw_v * 3.8f) * 0.62f;
            if (v > 1.0f) v = 1.0f;
            if (v < 0.0f) v = 0.0f;

            if (v >= s_bands[b]) {
                s_bands[b] = s_bands[b] * 0.25f + v * 0.75f;
            } else {
                s_bands[b] = s_bands[b] * 0.76f + v * 0.24f;
            }
            if (s_bands[b] >= s_peaks[b]) {
                s_peaks[b] = s_bands[b];
                s_peak_hold[b] = 10;
            } else if (s_peak_hold[b] > 0) {
                s_peak_hold[b]--;
            } else {
                s_peaks[b] -= 0.03f;
                if (s_peaks[b] < 0.0f) s_peaks[b] = 0.0f;
            }

            int wi = (int)(s_bands[b] * 255.0f);
            if (wi < 0) wi = 0;
            if (wi > 255) wi = 255;
            s_wf[wf_col * NUM_BANDS + b] = (uint8_t)wi;
        }
        s_wf_head = (s_wf_head + 1) % WF_COLS;
    }

    /* 6. Render selected visualizer inside plot box */
    fill_rect(fb, dw, dh, PLOT_X, PLOT_Y, PLOT_W, PLOT_H, 0x0000);

    if (mode == 0) {
        /* 24-Band Color Spectrum Analyzer */
        uint16_t grid_col = rgb565(28, 38, 52);
        for (int g = 1; g <= 4; g++) {
            int gy = PLOT_Y + g * 36;
            for (int gx = PLOT_X + 2; gx < PLOT_X + PLOT_W - 2; gx += 6) {
                fb[gy * dw + gx] = grid_col;
            }
        }
        for (int b = 0; b < NUM_BANDS; b++) {
            int bx = PLOT_X + 6 + b * 12;
            int bw = 10;
            int bh = (int)(s_bands[b] * (float)(PLOT_H - 8));
            if (bh < 2) bh = 2;
            int y_top = PLOT_Y + PLOT_H - 4 - bh;
            int y_bot = PLOT_Y + PLOT_H - 4;
            for (int yy = y_top; yy < y_bot; yy++) {
                /* Segmented LED bar aesthetic (1 px dark gap every 5 px) */
                if (((y_bot - yy) % 5) == 0) continue;
                int pct = ((y_bot - yy) * 100) / (PLOT_H - 8);
                uint16_t col = bar_color_for_y(pct);
                uint16_t *row = fb + yy * dw + bx;
                for (int xx = 0; xx < bw; xx++) row[xx] = col;
            }
            int ph = (int)(s_peaks[b] * (float)(PLOT_H - 8));
            if (ph > 2) {
                int py = PLOT_Y + PLOT_H - 4 - ph;
                fill_rect(fb, dw, dh, bx, py - 2, bw, 2, rgb565(220, 250, 255));
            }
        }
    } else if (mode == 1) {
        /* Oscilloscope + Mini 24-Band Spectrum */
        int mid_y = PLOT_Y + 42;
        int scope_h = 38;
        uint16_t axis_col = rgb565(36, 48, 60);
        for (int x = PLOT_X; x < PLOT_X + PLOT_W; x += 4) fb[mid_y * dw + x] = axis_col;
        fill_rect(fb, dw, dh, PLOT_X, PLOT_Y + 88, PLOT_W, 1, rgb565(45, 70, 90));

        float scope_mul = (gain_idx == 0) ? 0.08f : ((gain_idx == 1) ? 0.16f : 0.28f);
        uint16_t trace_col = rgb565(60, 255, 130);
        int prev_x = PLOT_X + 2;
        int prev_y = mid_y;
        for (int i = 0; i < FFT_N; i++) {
            int sx = PLOT_X + 2 + ((i * (PLOT_W - 6)) / (FFT_N - 1));
            int dy = (int)((float)s_raw[i] * scope_mul);
            if (dy > scope_h) dy = scope_h;
            if (dy < -scope_h) dy = -scope_h;
            int sy = mid_y - dy;
            if (i > 0) draw_line(fb, dw, dh, prev_x, prev_y, sx, sy, trace_col);
            prev_x = sx;
            prev_y = sy;
        }

        int mini_bot = PLOT_Y + PLOT_H - 4;
        int mini_h = 80;
        for (int b = 0; b < NUM_BANDS; b++) {
            int bx = PLOT_X + 6 + b * 12;
            int bh = (int)(s_bands[b] * (float)mini_h);
            if (bh < 2) bh = 2;
            int y_top = mini_bot - bh;
            for (int yy = y_top; yy < mini_bot; yy++) {
                int pct = ((mini_bot - yy) * 100) / mini_h;
                uint16_t col = bar_color_for_y(pct);
                uint16_t *row = fb + yy * dw + bx;
                for (int xx = 0; xx < 10; xx++) row[xx] = col;
            }
        }
    } else {
        /* Scrolling Spectrogram Waterfall (left -> right) */
        int row_h = PLOT_H / NUM_BANDS; /* 7 px per band -> 168 px */
        int y_base = PLOT_Y + (PLOT_H - row_h * NUM_BANDS) / 2;
        for (int c = 0; c < WF_COLS; c++) {
            int src_col = (s_wf_head + c) % WF_COLS;
            int px = PLOT_X + c * 2;
            for (int b = 0; b < NUM_BANDS; b++) {
                uint8_t val = s_wf[src_col * NUM_BANDS + (NUM_BANDS - 1 - b)];
                uint16_t col = s_wf_pal[val];
                int py = y_base + b * row_h;
                for (int yy = 0; yy < row_h; yy++) {
                    uint16_t *row = fb + (py + yy) * dw + px;
                    row[0] = col;
                    row[1] = col;
                }
            }
        }
    }

    /* Update side NeoPixel VU bars */
    float vu = (db_val - 34.0f) * (1.0f / 54.0f);
    update_neopixels(vu);

    int peak_hz = (peak_bin * s_sample_hz) / FFT_N;

    JSValue res = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, res, "db", JS_NewInt32(ctx, (int)db_val));
    JS_SetPropertyStr(ctx, res, "peakHz", JS_NewInt32(ctx, peak_hz));
    JS_SetPropertyStr(ctx, res, "rmsMilli", JS_NewInt32(ctx, (int)(rms_norm * 1000.0f)));
    return res;
}

JSValue js_init_module(JSContext *ctx)
{
    JSValue m = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, m, "init",
                      JS_NewCFunction(ctx, native_spec_init, "init", 1));
    JS_SetPropertyStr(ctx, m, "resetPeaks",
                      JS_NewCFunction(ctx, native_spec_reset_peaks, "resetPeaks", 0));
    JS_SetPropertyStr(ctx, m, "step",
                      JS_NewCFunction(ctx, native_spec_step, "step", 3));
    return m;
}
