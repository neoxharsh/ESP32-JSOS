/*
 * sand.c — Two-Phase Sand + Water + Magnetic Iron Simulator (320x240 Full-Screen)
 *
 * Grid: 64x48 cells rendered as 5x5 pixels in internal SRAM (.bss ~34 KB).
 * Features:
 *   - Sand (TYPE_SAND): heavy rounded pebbles (dry golden sand -> dark wet umber when soaked,
 *     plus charcoal/silver magnetic iron grains driven by BMM150). Sinks through water and
 *     displaces water droplets upward/sideways.
 *   - Water (TYPE_WATER): fluid azure droplets that level rapidly horizontally, fill air pockets
 *     underneath sand, seep into dry sand (wetting it), and slosh under 360 deg IMU gravity.
 */

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include "quickjs.h"
#include "js_display.h"
#include "js_imu.h"
#include "js_mag.h"
#include "js_neopixel.h"

int64_t esp_timer_get_time(void);

#define SW         64
#define SH         48
#define SCALE      5
#define CELLS      (SW * SH)
#define MAX_GRAINS 1250
#define NUM_PAL    4

#define TYPE_SAND  0
#define TYPE_WATER 1
#define META_WATER 0x80u
#define META_WET_MASK 0x7Fu

typedef struct {
    float x;
    float y;
    float vx;
    float vy;
} Grain;

/* All simulation state in zero-wait internal SRAM */
static Grain    s_grains[MAX_GRAINS];
static uint8_t  s_col[MAX_GRAINS];    /* 1..180 = sand, 181..235 = iron, 236..255 = water */
static uint8_t  s_meta[MAX_GRAINS];   /* bit7 = TYPE_WATER, bits0..6 = wetness (0..127) */
static uint16_t s_occ[CELLS];         /* 0 = empty, i+1 = grain index */
static uint16_t s_prev_c[CELLS];      /* previously rendered primary RGB565 per cell */
static int      s_num_grains = 0;

static uint16_t s_pal[256];
static uint16_t s_pal_hi[256];
static uint16_t s_pal_lo[256];
static uint16_t s_pal_wet[256];
static int      s_pal_id = -1;
static int      s_force_full = 1;
static uint32_t s_rng = 0xA5A51337u;
static int      s_flip_led = 0;

static int64_t  s_init_us = 0;
static int64_t  s_prev_step_us = 0;
static int64_t  s_last_mag_us = 0;
static int32_t  s_mx0 = 0, s_my0 = 0, s_mz0 = 0;
static int      s_mag_cal = 0;
static float    s_dmx = 0.0f, s_dmy = 0.0f, s_dmz = 0.0f;

static float    s_np_rgb[10][3];
static int32_t  s_stats[8];

static const uint8_t s_right_norm[5] = {0, 1, 2, 3, 4};
static const uint8_t s_left_norm[5]  = {9, 8, 7, 6, 5};
static const uint8_t s_right_flip[5] = {4, 3, 2, 1, 0};
static const uint8_t s_left_flip[5]  = {5, 6, 7, 8, 9};

static inline uint32_t xorshift32(void)
{
    uint32_t x = s_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_rng = x ? x : 0x6C078965u;
    return s_rng;
}

static inline float rand_f(float lo, float hi)
{
    float u = (float)(xorshift32() & 0xFFFFu) * (1.0f / 65535.0f);
    return lo + u * (hi - lo);
}

static inline uint16_t rgb565(int r, int g, int b)
{
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static void build_palette(int id)
{
    id = ((id % NUM_PAL) + NUM_PAL) % NUM_PAL;
    if (s_pal_id == id) return;
    s_pal_id = id;
    s_force_full = 1;
    s_pal[0] = s_pal_hi[0] = s_pal_lo[0] = s_pal_wet[0] = 0x0000;

    for (int v = 1; v < 256; v++) {
        int r = 0, g = 0, b = 0;
        if (v <= 180) {
            float t = (float)(v - 1) * (1.0f / 179.0f);
            if (id == 0) {
                r = (int)(190.0f + t * 60.0f);
                g = (int)(135.0f + t * 80.0f);
                b = (int)(55.0f  + t * 65.0f);
            } else if (id == 1) {
                r = (int)(180.0f + t * 70.0f);
                g = (int)(70.0f  + t * 85.0f);
                b = (int)(40.0f  + t * 45.0f);
            } else if (id == 2) {
                r = (int)(145.0f + t * 105.0f);
                g = (int)(90.0f  + t * 100.0f);
                b = (int)(35.0f  + t * 45.0f);
            } else {
                float h = t * 6.0f;
                int seg = (int)h;
                float f = h - (float)seg;
                int q = (int)(235.0f * (1.0f - f));
                int u = (int)(235.0f * f);
                if (seg == 0)      { r = 235; g = u;   b = 45;  }
                else if (seg == 1) { r = q;   g = 235; b = 45;  }
                else if (seg == 2) { r = 45;  g = 235; b = u;   }
                else if (seg == 3) { r = 45;  g = q;   b = 235; }
                else if (seg == 4) { r = u;   g = 45;  b = 235; }
                else               { r = 235; g = 45;  b = q;   }
            }
        } else if (v <= 235) {
            /* Charcoal-to-silver magnetic iron filings */
            float t = (float)(v - 181) * (1.0f / 54.0f);
            int lum = (int)(95.0f + t * 135.0f);
            r = lum; g = lum; b = lum + 10;
        } else {
            /* Water shades (236..255): deep cerulean to bright aqua */
            float t = (float)(v - 236) * (1.0f / 19.0f);
            r = (int)(20.0f  + t * 55.0f);
            g = (int)(135.0f + t * 85.0f);
            b = (int)(225.0f + t * 30.0f);
        }
        s_pal[v]     = rgb565(r, g, b);
        s_pal_hi[v]  = rgb565(r + 36, g + 36, b + 36);
        s_pal_lo[v]  = rgb565((r * 2) / 3, (g * 2) / 3, (b * 2) / 3);
        s_pal_wet[v] = rgb565((r * 55) / 100, (g * 54) / 100, (b * 62) / 100);
    }
}

static int add_grain(int gx, int gy, int kind)
{
    /* kind: 0 = dry sand, 1 = magnetic iron sand, 2 = water */
    if (s_num_grains >= MAX_GRAINS) return 0;
    if ((unsigned)gx >= SW || (unsigned)gy >= SH) return 0;
    int cell = gy * SW + gx;
    if (s_occ[cell] != 0) return 0;

    int idx = s_num_grains++;
    Grain *g = &s_grains[idx];
    g->x = (float)gx + 0.5f;
    g->y = (float)gy + 0.5f;
    g->vx = rand_f(-5.0f, 5.0f);
    g->vy = rand_f(-2.0f, 4.0f);
    if (kind == 2) {
        s_col[idx]  = (uint8_t)(236 + (xorshift32() % 20u));
        s_meta[idx] = META_WATER;
    } else if (kind == 1) {
        s_col[idx]  = (uint8_t)(181 + (xorshift32() % 55u));
        s_meta[idx] = 0;
    } else {
        s_col[idx]  = (uint8_t)(1 + (xorshift32() % 180u));
        s_meta[idx] = 0;
    }
    s_occ[cell] = (uint16_t)(idx + 1);
    return 1;
}

static void seed_sand(int target)
{
    if (target > MAX_GRAINS) target = MAX_GRAINS;
    memset(s_occ, 0, sizeof(s_occ));
    s_num_grains = 0;

    for (int y = SH - 2; y >= 16 && s_num_grains < target; y--) {
        for (int x = 3; x < SW - 3 && s_num_grains < target; x++) {
            int dx = x - (SW / 2);
            int dune = (dx * dx) / 42;
            if (y < 28 + dune) continue;
            if ((xorshift32() % 100u) < 92u) {
                add_grain(x, y, ((xorshift32() % 7u) == 0) ? 1 : 0);
            }
        }
    }
    s_force_full = 1;
}

static void sample_mag_and_tare(bool force_tare)
{
    int16_t mx = 0, my = 0, mz = 0;
    if (!js_mag_read_raw(&mx, &my, &mz)) return;

    if (force_tare || !s_mag_cal) {
        s_mx0 = mx; s_my0 = my; s_mz0 = mz;
        s_mag_cal = 1;
        s_dmx = s_dmy = s_dmz = 0.0f;
        return;
    }

    float dx = (float)(mx - s_mx0);
    float dy = (float)(my - s_my0);
    float dz = (float)(mz - s_mz0);

    s_dmx = (fabsf(dx) < 40.0f) ? 0.0f : dx;
    s_dmy = (fabsf(dy) < 40.0f) ? 0.0f : dy;
    s_dmz = (fabsf(dz) < 40.0f) ? 0.0f : dz;
}

static inline int try_move_empty(Grain *g, uint16_t id1, int cx, int cy, int tx, int ty)
{
    if ((unsigned)tx >= SW || (unsigned)ty >= SH) return 0;
    int tcell = ty * SW + tx;
    if (s_occ[tcell] != 0) return 0;
    s_occ[cy * SW + cx] = 0;
    s_occ[tcell] = id1;
    g->x = (float)tx + 0.5f;
    g->y = (float)ty + 0.5f;
    return 1;
}

static inline void swap_cells(int c1, int c2, float fx, float fy, int sand_sinking)
{
    uint16_t id1 = s_occ[c1];
    uint16_t id2 = s_occ[c2];
    if (!id1 || !id2) return;

    s_occ[c1] = id2;
    s_occ[c2] = id1;

    int x1 = c1 % SW, y1 = c1 / SW;
    int x2 = c2 % SW, y2 = c2 / SW;
    Grain *g1 = &s_grains[id1 - 1];
    Grain *g2 = &s_grains[id2 - 1];
    g1->x = (float)x2 + 0.5f;
    g1->y = (float)y2 + 0.5f;
    g2->x = (float)x1 + 0.5f;
    g2->y = (float)y1 + 0.5f;

    if (sand_sinking) {
        /* g1 is heavy sand sinking, g2 is displaced water bubbling opposite gravity */
        g1->vx *= 0.62f;
        g1->vy *= 0.62f;
        s_meta[id1 - 1] = META_WET_MASK;
        g2->vx -= fx * 18.0f + rand_f(-10.0f, 10.0f);
        g2->vy -= fy * 18.0f + rand_f(-10.0f, 10.0f);
    } else {
        /* g1 is water seeping down into g2 sand */
        s_meta[id2 - 1] = META_WET_MASK;
        g1->vx *= 0.55f;
        g1->vy *= 0.55f;
    }
}

static void update_neopixels(const uint16_t sand_cnt[2][5],
                             const uint16_t water_cnt[2][5],
                             const uint16_t mot_cnt[2][5],
                             float mag_strength, int pal_id)
{
    const uint8_t *rmap = s_flip_led ? s_right_flip : s_right_norm;
    const uint8_t *lmap = s_flip_led ? s_left_flip  : s_left_norm;

    float br = 245.0f, bg = 175.0f, bb = 65.0f;
    if (pal_id == 1)      { br = 255.0f; bg = 80.0f;  bb = 45.0f;  }
    else if (pal_id == 2) { br = 230.0f; bg = 140.0f; bb = 45.0f;  }
    else if (pal_id == 3) { br = 200.0f; bg = 130.0f; bb = 255.0f; }

    float m_mix = mag_strength;
    if (m_mix > 1.0f) m_mix = 1.0f;

    for (int side = 0; side < 2; side++) {
        for (int k = 0; k < 5; k++) {
            int led = (side == 0) ? rmap[k] : lmap[k];
            int tot_i = (int)sand_cnt[side][k] + (int)water_cnt[side][k];
            float pile = (float)tot_i * (1.0f / 42.0f);
            if (pile > 1.0f) pile = 1.0f;
            float kin = (float)mot_cnt[side][k] * (1.0f / 14.0f);
            if (kin > 1.0f) kin = 1.0f;

            float w_ratio = tot_i ? ((float)(((int)water_cnt[side][k] * 256) / tot_i) * (1.0f / 256.0f)) : 0.0f;
            float sr = br * (1.0f - w_ratio) + 25.0f  * w_ratio;
            float sg = bg * (1.0f - w_ratio) + 170.0f * w_ratio;
            float sb = bb * (1.0f - w_ratio) + 255.0f * w_ratio;

            float glow = pile * 0.42f + kin * 0.78f;
            if (glow > 1.0f) glow = 1.0f;

            float tr = (sr * (1.0f - m_mix) + 215.0f * m_mix) * glow;
            float tg = (sg * (1.0f - m_mix) + 225.0f * m_mix) * glow;
            float tb = (sb * (1.0f - m_mix) + 255.0f * m_mix) * glow;

            float a_r = (tr > s_np_rgb[led][0]) ? 0.55f : 0.25f;
            float a_g = (tg > s_np_rgb[led][1]) ? 0.55f : 0.25f;
            float a_b = (tb > s_np_rgb[led][2]) ? 0.55f : 0.25f;
            s_np_rgb[led][0] += (tr - s_np_rgb[led][0]) * a_r;
            s_np_rgb[led][1] += (tg - s_np_rgb[led][1]) * a_g;
            s_np_rgb[led][2] += (tb - s_np_rgb[led][2]) * a_b;

            js_np_set_pixel_raw(led,
                (int)(s_np_rgb[led][0] + 0.5f),
                (int)(s_np_rgb[led][1] + 0.5f),
                (int)(s_np_rgb[led][2] + 0.5f));
        }
    }
    js_np_show_raw();
}

static JSValue native_sand_init(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    int amount = 720;
    int pal = 0;
    if (argc >= 1) {
        int32_t seed_v = 0;
        if (JS_ToInt32(ctx, &seed_v, argv[0]) == 0 && seed_v != 0) {
            s_rng = (uint32_t)seed_v ^ 0x9E3779B9u;
        }
    }
    if (argc >= 2) {
        int32_t n = 0;
        if (JS_ToInt32(ctx, &n, argv[1]) == 0 && n > 20 && n <= MAX_GRAINS) amount = n;
    }
    if (argc >= 3) {
        int32_t p = 0;
        if (JS_ToInt32(ctx, &p, argv[2]) == 0) pal = p;
    }

    build_palette(pal);
    seed_sand(amount);
    memset(s_prev_c, 0xFF, sizeof(s_prev_c));
    memset(s_np_rgb, 0, sizeof(s_np_rgb));
    s_init_us = esp_timer_get_time();
    s_prev_step_us = s_init_us;
    s_last_mag_us = 0;
    s_mag_cal = 0;
    s_dmx = s_dmy = s_dmz = 0.0f;
    return JS_NewInt32(ctx, s_num_grains);
}

static JSValue native_sand_palette(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv)
{
    int32_t id = (s_pal_id + 1) % NUM_PAL;
    if (argc >= 1) JS_ToInt32(ctx, &id, argv[0]);
    build_palette(id);
    return JS_NewInt32(ctx, s_pal_id);
}

static JSValue native_sand_redraw(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    s_force_full = 1;
    return JS_NewInt32(ctx, 0);
}

static JSValue native_sand_calibrate(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv)
{
    sample_mag_and_tare(true);
    return JS_NewInt32(ctx, s_mag_cal ? 1 : 0);
}

static JSValue native_sand_flip_led(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv)
{
    s_flip_led = !s_flip_led;
    return JS_NewInt32(ctx, s_flip_led);
}

/* pour(cx, cy, count, kind): kind 0=sand(+iron mix), 2=water */
static JSValue native_sand_pour(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    int32_t cx = SW / 2, cy = 6, count = 40, kind = 0;
    if (argc >= 1) JS_ToInt32(ctx, &cx, argv[0]);
    if (argc >= 2) JS_ToInt32(ctx, &cy, argv[1]);
    if (argc >= 3) JS_ToInt32(ctx, &count, argv[2]);
    if (argc >= 4) JS_ToInt32(ctx, &kind, argv[3]);

    int added = 0;
    for (int i = 0; i < count * 4 && added < count && s_num_grains < MAX_GRAINS; i++) {
        int px = cx + (int)(xorshift32() % 13u) - 6;
        int py = cy + (int)(xorshift32() % 7u) - 3;
        int k = (kind == 2) ? 2 : (((xorshift32() % 7u) == 0) ? 1 : 0);
        added += add_grain(px, py, k);
    }
    return JS_NewInt32(ctx, added);
}

static JSValue native_sand_step(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    int64_t t0 = esp_timer_get_time();
    uint16_t *fb = js_display_framebuffer();
    int w = js_display_width();
    if (!fb) return JS_NewInt32(ctx, -1);
    if (s_pal_id < 0) build_palette(0);

    float frame_dt = (float)(uint32_t)(t0 - s_prev_step_us) * 0.000001f;
    s_prev_step_us = t0;
    if (frame_dt < 0.004f) frame_dt = 0.016f;
    if (frame_dt > 0.045f) frame_dt = 0.045f;

    float ax = 0.0f, ay = 0.0f, az = 1.0f;
    float gx = 0.0f, gy = 0.0f, gz = 0.0f, temp = 0.0f;
    js_imu_read_raw(&ax, &ay, &az, &gx, &gy, &gz, &temp);

    if (!s_mag_cal) {
        if ((t0 - s_init_us) >= 250000) {
            sample_mag_and_tare(true);
            s_last_mag_us = t0;
        }
    } else if ((t0 - s_last_mag_us) >= 80000) {
        sample_mag_and_tare(false);
        s_last_mag_us = t0;
    }

    float grav_x = -ax;
    float grav_y = ay;

    float a2 = ax * ax + ay * ay + az * az;
    int shake = (fabsf(a2 - 1.25f) > 0.85f) ? 1 : 0;

    float mx_pull = s_dmx * (1.0f / 260.0f);
    float my_pull = s_dmy * (1.0f / 260.0f);
    float mz_swirl = s_dmz * (1.0f / 280.0f);
    if (mx_pull > 1.5f) mx_pull = 1.5f; else if (mx_pull < -1.5f) mx_pull = -1.5f;
    if (my_pull > 1.5f) my_pull = 1.5f; else if (my_pull < -1.5f) my_pull = -1.5f;
    if (mz_swirl > 1.4f) mz_swirl = 1.4f; else if (mz_swirl < -1.4f) mz_swirl = -1.4f;
    float mag_dist = (fabsf(s_dmx) + fabsf(s_dmy) + fabsf(s_dmz)) * (1.0f / 500.0f);
    int swirl_active = (fabsf(mz_swirl) > 0.28f) ? 1 : 0;

    const int SUBS = 2;
    float dt = frame_dt * 0.5f;
    const float GRAV = 230.0f;
    const float VMAX = 60.0f;

    int moved = 0;
    int y_rev = (grav_y >= 0.0f) ? 1 : 0;
    int x_rev = (grav_x >= 0.0f) ? 1 : 0;

    for (int sub = 0; sub < SUBS; sub++) {
        int xr = x_rev ^ (sub & 1);
        for (int yi = 0; yi < SH; yi++) {
            int cy = y_rev ? (SH - 1 - yi) : yi;
            int row = cy * SW;
            for (int xi = 0; xi < SW; xi++) {
                int cx = xr ? (SW - 1 - xi) : xi;
                int c1 = row + cx;
                uint16_t id1 = s_occ[c1];
                if (!id1) continue;

                int i = (int)(id1 - 1);
                Grain *g = &s_grains[i];
                uint8_t meta = s_meta[i];
                int is_water = (meta & META_WATER) ? 1 : 0;
                int is_mag   = (!is_water && s_col[i] >= 181);

                /* Dry sand gradually when not touching water; soak if adjacent to water */
                if (!is_water && sub == 0) {
                    int near_w = 0;
                    if (cx > 0      && s_occ[c1 - 1]  && (s_meta[s_occ[c1 - 1]  - 1] & META_WATER)) near_w = 1;
                    if (cx + 1 < SW && s_occ[c1 + 1]  && (s_meta[s_occ[c1 + 1]  - 1] & META_WATER)) near_w = 1;
                    if (cy > 0      && s_occ[c1 - SW] && (s_meta[s_occ[c1 - SW] - 1] & META_WATER)) near_w = 1;
                    if (cy + 1 < SH && s_occ[c1 + SW] && (s_meta[s_occ[c1 + SW] - 1] & META_WATER)) near_w = 1;
                    if (near_w) {
                        s_meta[i] = META_WET_MASK;
                    } else if ((meta & META_WET_MASK) > 0 && (xorshift32() & 7u) == 0) {
                        s_meta[i] = (uint8_t)((meta & META_WET_MASK) - 1);
                    }
                }

                float fx = grav_x;
                float fy = grav_y;
                if (is_mag) {
                    fx += mx_pull;
                    fy += my_pull;
                    if (swirl_active) {
                        float rx = (g->x - (float)(SW / 2)) * (1.0f / 24.0f);
                        float ry = (g->y - (float)(SH / 2)) * (1.0f / 24.0f);
                        fx -= ry * mz_swirl;
                        fy += rx * mz_swirl;
                    }
                }

                float drag = (!is_water && (meta & META_WET_MASK)) ? 0.86f : 0.96f;
                g->vx = g->vx * drag + fx * GRAV * dt;
                g->vy = g->vy * drag + fy * GRAV * dt;
                if (shake && (xorshift32() & 7u) == 0) {
                    g->vx += rand_f(-35.0f, 35.0f);
                    g->vy += rand_f(-35.0f, 35.0f);
                }

                if (g->vx > VMAX) g->vx = VMAX; else if (g->vx < -VMAX) g->vx = -VMAX;
                if (g->vy > VMAX) g->vy = VMAX; else if (g->vy < -VMAX) g->vy = -VMAX;

                float nx = g->x + g->vx * dt;
                float ny = g->y + g->vy * dt;

                if (nx < 0.05f) {
                    nx = 0.05f;
                    if (g->vx < 0.0f) g->vx = -g->vx * 0.22f;
                } else if (nx >= (float)SW - 0.05f) {
                    nx = (float)SW - 0.05f;
                    if (g->vx > 0.0f) g->vx = -g->vx * 0.22f;
                }
                if (ny < 0.05f) {
                    ny = 0.05f;
                    if (g->vy < 0.0f) g->vy = -g->vy * 0.22f;
                } else if (ny >= (float)SH - 0.05f) {
                    ny = (float)SH - 0.05f;
                    if (g->vy > 0.0f) g->vy = -g->vy * 0.22f;
                }

                int tx = (int)nx;
                int ty = (int)ny;
                if (tx == cx && ty == cy) {
                    g->x = nx;
                    g->y = ny;
                    continue;
                }

                int tcell = ty * SW + tx;
                uint16_t occ_t = s_occ[tcell];
                if (occ_t == 0) {
                    s_occ[c1] = 0;
                    s_occ[tcell] = id1;
                    g->x = nx;
                    g->y = ny;
                    moved++;
                    continue;
                }

                /* Sand landing on Water: heavy sand sinks and displaces lighter water up/aside */
                if (!is_water && (s_meta[occ_t - 1] & META_WATER)) {
                    swap_cells(c1, tcell, fx, fy, 1);
                    moved++;
                    continue;
                }

                int sx = (tx > cx) ? 1 : (tx < cx ? -1 : ((fx >= 0.0f) ? 1 : -1));
                int sy = (ty > cy) ? 1 : (ty < cy ? -1 : ((fy >= 0.0f) ? 1 : -1));
                int flip = (int)(xorshift32() & 1u);
                int slid = 0;

                if (is_water) {
                    /* Water: fast diagonal fall + horizontal pool leveling + sand seepage */
                    int first_x = flip ? -1 : 1;
                    if (ty != cy) {
                        slid = try_move_empty(g, id1, cx, cy, cx + first_x, ty)
                            || try_move_empty(g, id1, cx, cy, cx - first_x, ty);
                    } else if (tx != cx) {
                        int first_y = flip ? -1 : 1;
                        slid = try_move_empty(g, id1, cx, cy, tx, cy + first_y)
                            || try_move_empty(g, id1, cx, cy, tx, cy - first_y);
                    }

                    /* Fluid horizontal/tangential dispersion up to 3 cells so water levels out cleanly */
                    if (!slid) {
                        int along_y = (fabsf(fy) >= fabsf(fx));
                        int step_dir = first_x;
                        for (int pass = 0; pass < 2 && !slid; pass++) {
                            int d = (pass == 0) ? step_dir : -step_dir;
                            for (int dist = 1; dist <= 3; dist++) {
                                int px = along_y ? (cx + d * dist) : cx;
                                int py = along_y ? cy : (cy + d * dist);
                                if ((unsigned)px >= SW || (unsigned)py >= SH) break;
                                int pcell = py * SW + px;
                                if (s_occ[pcell] == 0) {
                                    s_occ[c1] = 0;
                                    s_occ[pcell] = id1;
                                    g->x = (float)px + 0.5f;
                                    g->y = (float)py + 0.5f;
                                    if (along_y) g->vx = (float)d * 18.0f;
                                    else         g->vy = (float)d * 18.0f;
                                    slid = 1;
                                    break;
                                }
                                /* Stop looking past solid sand (can pass through water) */
                                if (!(s_meta[s_occ[pcell] - 1] & META_WATER)) break;
                            }
                        }
                    }

                    /* Water seepage through sand: soak dry sand & percolate down into air pockets */
                    if (!slid && !(s_meta[occ_t - 1] & META_WATER)) {
                        int j = (int)(occ_t - 1);
                        int dry_target = ((s_meta[j] & META_WET_MASK) < 30);
                        int void_below = 0;
                        int bx = tx + (tx - cx);
                        int by = ty + (ty - cy);
                        if ((unsigned)bx < SW && (unsigned)by < SH && s_occ[by * SW + bx] == 0) {
                            void_below = 1;
                        }
                        if (void_below || (dry_target && (xorshift32() & 7u) == 0)) {
                            swap_cells(c1, tcell, fx, fy, 0);
                            slid = 1;
                        } else {
                            s_meta[j] = META_WET_MASK;
                        }
                    }

                    if (slid) {
                        moved++;
                    } else {
                        g->vx *= 0.45f;
                        g->vy *= 0.45f;
                        g->x = (float)cx + 0.5f;
                        g->y = (float)cy + 0.5f;
                    }
                } else {
                    /* Sand blocked by Sand: avalanche slide + splash + sink through diagonal Water */
                    if (tx != cx && ty != cy) {
                        slid = flip
                            ? (try_move_empty(g, id1, cx, cy, tx, cy) || try_move_empty(g, id1, cx, cy, cx, ty))
                            : (try_move_empty(g, id1, cx, cy, cx, ty) || try_move_empty(g, id1, cx, cy, tx, cy));
                    } else if (ty != cy) {
                        int first_x = (fabsf(fx) > 0.25f * fabsf(fy)) ? sx : (flip ? -1 : 1);
                        slid = try_move_empty(g, id1, cx, cy, cx + first_x, ty)
                            || try_move_empty(g, id1, cx, cy, cx - first_x, ty);
                        if (!slid && fabsf(fx) > 0.26f * fabsf(fy)) {
                            slid = try_move_empty(g, id1, cx, cy, cx + sx, cy);
                        }
                        if (!slid) {
                            /* Check if diagonal below is Water -> sink & displace water */
                            int dx1 = cx + first_x;
                            if ((unsigned)dx1 < SW && s_occ[ty * SW + dx1] &&
                                (s_meta[s_occ[ty * SW + dx1] - 1] & META_WATER)) {
                                swap_cells(c1, ty * SW + dx1, fx, fy, 1);
                                slid = 1;
                            }
                        } else {
                            g->vx = g->vx * 0.85f + (float)first_x * fabsf(g->vy) * 0.28f;
                            g->vy *= 0.65f;
                        }
                    } else {
                        int first_y = (fabsf(fy) > 0.25f * fabsf(fx)) ? sy : (flip ? -1 : 1);
                        slid = try_move_empty(g, id1, cx, cy, tx, cy + first_y)
                            || try_move_empty(g, id1, cx, cy, tx, cy - first_y);
                        if (!slid && fabsf(fy) > 0.26f * fabsf(fx)) {
                            slid = try_move_empty(g, id1, cx, cy, cx, cy + sy);
                        }
                        if (slid) {
                            g->vy = g->vy * 0.85f + (float)first_y * fabsf(g->vx) * 0.28f;
                            g->vx *= 0.65f;
                        }
                    }

                    if (slid) {
                        moved++;
                    } else {
                        g->vx *= 0.20f;
                        g->vy *= 0.20f;
                        g->x = (float)cx + 0.5f;
                        g->y = (float)cy + 0.5f;
                    }
                }
            }
        }
    }

    uint16_t sand_cnt[2][5], water_cnt[2][5], mot_cnt[2][5];
    memset(sand_cnt, 0, sizeof(sand_cnt));
    memset(water_cnt, 0, sizeof(water_cnt));
    memset(mot_cnt, 0, sizeof(mot_cnt));

    uint8_t row_min_x[SH];
    int8_t  row_max_x[SH];

    for (int y = 0; y < SH; y++) {
        int row = y * SW;
        int b_y = (y * 5) / SH;
        uint8_t rmin = SW;
        int8_t  rmax = -1;

        uint16_t *fb0 = fb + (y * SCALE) * w;
        uint16_t *fb1 = fb0 + w;
        uint16_t *fb2 = fb1 + w;
        uint16_t *fb3 = fb2 + w;
        uint16_t *fb4 = fb3 + w;

        for (int x = 0; x < SW; x++) {
            int idx = row + x;
            uint16_t occ = s_occ[idx];
            uint16_t vis_key = 0;
            uint8_t cur = 0;
            int is_w = 0;
            int is_wet = 0;

            if (occ) {
                int j = (int)(occ - 1);
                cur = s_col[j];
                uint8_t m = s_meta[j];
                is_w = (m & META_WATER) ? 1 : 0;
                is_wet = (!is_w && (m & META_WET_MASK) > 0) ? 1 : 0;
                vis_key = (uint16_t)(cur | (is_wet ? 0x100u : 0u));

                if (x < 10 || x >= SW - 10) {
                    int side = (x < 10) ? 1 : 0;
                    if (is_w) water_cnt[side][b_y]++;
                    else      sand_cnt[side][b_y]++;
                    Grain *gg = &s_grains[j];
                    if (fabsf(gg->vx) + fabsf(gg->vy) > 9.0f) mot_cnt[side][b_y]++;
                }
            }

            if (!s_force_full && vis_key == s_prev_c[idx]) continue;
            s_prev_c[idx] = vis_key;
            if ((uint8_t)x < rmin) rmin = (uint8_t)x;
            if ((int8_t)x > rmax)  rmax = (int8_t)x;

            int fx = x * SCALE;
            if (cur == 0) {
                for (int k = 0; k < 5; k++) {
                    fb0[fx + k] = 0; fb1[fx + k] = 0; fb2[fx + k] = 0;
                    fb3[fx + k] = 0; fb4[fx + k] = 0;
                }
            } else if (is_w) {
                /* Continuous fluid droplet fill */
                uint16_t c  = s_pal[cur];
                uint16_t hi = s_pal_hi[cur];
                for (int k = 0; k < 5; k++) {
                    fb0[fx + k] = c; fb1[fx + k] = c; fb2[fx + k] = c;
                    fb3[fx + k] = c; fb4[fx + k] = c;
                }
                fb1[fx + 1] = hi;
            } else {
                /* Rounded 5x5 sand pebble (darkened when soaked by water) */
                uint16_t c  = is_wet ? s_pal_wet[cur] : s_pal[cur];
                uint16_t hi = is_wet ? s_pal[cur]     : s_pal_hi[cur];
                uint16_t lo = is_wet ? s_pal_lo[cur]  : s_pal_lo[cur];

                fb0[fx] = 0;  fb0[fx+1] = hi; fb0[fx+2] = c;  fb0[fx+3] = c;  fb0[fx+4] = 0;
                fb1[fx] = hi; fb1[fx+1] = hi; fb1[fx+2] = c;  fb1[fx+3] = c;  fb1[fx+4] = lo;
                fb2[fx] = c;  fb2[fx+1] = c;  fb2[fx+2] = c;  fb2[fx+3] = lo; fb2[fx+4] = lo;
                fb3[fx] = c;  fb3[fx+1] = c;  fb3[fx+2] = lo; fb3[fx+3] = lo; fb3[fx+4] = lo;
                fb4[fx] = 0;  fb4[fx+1] = lo; fb4[fx+2] = lo; fb4[fx+3] = lo; fb4[fx+4] = 0;
            }
        }
        row_min_x[y] = rmin;
        row_max_x[y] = rmax;
    }
    s_force_full = 0;

    int32_t do_flush = 1;
    if (argc >= 1 && JS_ToInt32(ctx, &do_flush, argv[0]) == 0 && !do_flush) {
        do_flush = 0;
    }

    if (do_flush) {
        int y = 0;
        while (y < SH) {
            if (row_max_x[y] < 0) { y++; continue; }
            int by0 = y;
            int min_x = row_min_x[y];
            int max_x = row_max_x[y];
            int by1 = y;
            y++;
            while (y < SH) {
                if (row_max_x[y] >= 0) {
                    if (row_min_x[y] < min_x) min_x = row_min_x[y];
                    if (row_max_x[y] > max_x) max_x = row_max_x[y];
                    by1 = y;
                    y++;
                } else if (y + 1 < SH && row_max_x[y + 1] >= 0) {
                    y++;
                } else {
                    break;
                }
            }
            int rx = min_x * SCALE;
            int ry = by0 * SCALE;
            int rw = (max_x - min_x + 1) * SCALE;
            int rh = (by1 - by0 + 1) * SCALE;
            if (rx & 1) { rx--; rw++; }
            if (rw & 1) { rw++; }
            if (rx + rw > w) rw = w - rx;
            js_display_hw_flush_rect(rx, ry, rw, rh);
        }
    }

    update_neopixels(sand_cnt, water_cnt, mot_cnt, mag_dist, s_pal_id);

    uint32_t dt_us = (uint32_t)(esp_timer_get_time() - t0);
    s_stats[0] = (int32_t)(grav_x * 1000.0f);
    s_stats[1] = (int32_t)(grav_y * 1000.0f);
    s_stats[2] = (int32_t)s_dmx;
    s_stats[3] = (int32_t)s_dmy;
    s_stats[4] = (int32_t)s_dmz;
    s_stats[5] = (int32_t)moved;
    s_stats[6] = (int32_t)s_num_grains;
    s_stats[7] = (int32_t)dt_us;

    return JS_NewInt32(ctx, moved);
}

static JSValue native_sand_stat(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    int32_t idx = 0;
    if (argc >= 1) JS_ToInt32(ctx, &idx, argv[0]);
    if (idx < 0 || idx >= 8) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, s_stats[idx]);
}

JSValue js_init_module(JSContext *ctx)
{
    JSValue mod = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, mod, "init",
                      JS_NewCFunction(ctx, native_sand_init, "init", 3));
    JS_SetPropertyStr(ctx, mod, "step",
                      JS_NewCFunction(ctx, native_sand_step, "step", 1));
    JS_SetPropertyStr(ctx, mod, "stat",
                      JS_NewCFunction(ctx, native_sand_stat, "stat", 1));
    JS_SetPropertyStr(ctx, mod, "palette",
                      JS_NewCFunction(ctx, native_sand_palette, "palette", 1));
    JS_SetPropertyStr(ctx, mod, "redraw",
                      JS_NewCFunction(ctx, native_sand_redraw, "redraw", 0));
    JS_SetPropertyStr(ctx, mod, "calibrate",
                      JS_NewCFunction(ctx, native_sand_calibrate, "calibrate", 0));
    JS_SetPropertyStr(ctx, mod, "flipLed",
                      JS_NewCFunction(ctx, native_sand_flip_led, "flipLed", 0));
    JS_SetPropertyStr(ctx, mod, "pour",
                      JS_NewCFunction(ctx, native_sand_pour, "pour", 4));
    return mod;
}
