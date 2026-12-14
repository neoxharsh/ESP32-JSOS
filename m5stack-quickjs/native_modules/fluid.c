/*
 * fluid.c — Real-Time Free-Surface 2D SPH Fluid Simulator (320x240 Full-Screen)
 *
 * Physics: Spatial-hashed Double-Density Relaxation SPH (Clavet et al.) with surface tension,
 * tuneable viscosity/density modes (Water, Lava, Plasma, Mercury), 360-deg SH200Q IMU gravity,
 * BMM150 magnetic pull/vortex, and smoothed metaball density-field rendering onto an 80x60 (4x4)
 * surface with foam crests, row-band dirty js_display_hw_flush_rect(), and side NeoPixels.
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

#define SW         80
#define SH         60
#define SCALE      4
#define CELLS      (SW * SH)

#define MAX_P      440
#define H_RAD      3.4f
#define H2         (H_RAD * H_RAD)
#define INV_H      (1.0f / H_RAD)
#define GW         24
#define GH         18
#define GCELLS     (GW * GH)
#define NUM_MODES  4
#define DT_SUB     0.012f
#define INV_DT_SUB (1.0f / DT_SUB)

typedef struct {
    float x;
    float y;
    float px;
    float py;
    float vx;
    float vy;
} Particle;

/* All simulation arrays live in internal 8-bit SRAM (~27 KB total) */
static Particle s_p[MAX_P];
static float    s_rho[MAX_P];
static float    s_rhon[MAX_P];
static float    s_press[MAX_P];
static float    s_pressn[MAX_P];
static int16_t  s_head[GCELLS];
static int16_t  s_next[MAX_P];

static uint8_t  s_field[CELLS];
static uint8_t  s_speed[CELLS];
static uint8_t  s_prev_vis[CELLS];
static int      s_num_p = 0;

static uint16_t s_pal[256];
static int      s_mode = -1;
static int      s_force_full = 1;
static uint32_t s_rng = 0x51F7D913u;
static int      s_flip_led = 0;

static int64_t  s_init_us = 0;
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

/* Hardware-FPU 1/sqrt(x) with zero soft-float __divsf3 */
static inline float fast_inv_sqrt(float x)
{
    float xhalf = 0.5f * x;
    int32_t i;
    memcpy(&i, &x, sizeof(i));
    i = 0x5f3759df - (i >> 1);
    memcpy(&x, &i, sizeof(x));
    x = x * (1.5f - xhalf * x * x);
    x = x * (1.5f - xhalf * x * x);
    return x;
}

static inline uint16_t rgb565(int r, int g, int b)
{
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static void build_palette(int mode)
{
    mode = ((mode % NUM_MODES) + NUM_MODES) % NUM_MODES;
    if (s_mode == mode) return;
    s_mode = mode;
    s_force_full = 1;

    for (int v = 0; v < 256; v++) {
        if (v < 20) {
            s_pal[v] = 0x0000;
            continue;
        }
        int r = 0, g = 0, b = 0;
        if (v >= 238) {
            float t = (float)(v - 238) * (1.0f / 17.0f);
            if (mode == 0)      { r = (int)(130 + t * 125); g = (int)(225 + t * 30); b = 255; }
            else if (mode == 1) { r = 255; g = (int)(210 + t * 45); b = (int)(80 + t * 140); }
            else if (mode == 2) { r = (int)(170 + t * 85); g = 255; b = (int)(180 + t * 75); }
            else                { r = (int)(220 + t * 35); g = (int)(225 + t * 30); b = (int)(235 + t * 20); }
        } else {
            float t = (float)(v - 20) * (1.0f / 217.0f);
            if (mode == 0) {
                if (t < 0.35f) {
                    float u = t * (1.0f / 0.35f);
                    r = (int)(55 - u * 35);
                    g = (int)(215 - u * 45);
                    b = 255;
                } else {
                    float u = (t - 0.35f) * (1.0f / 0.65f);
                    r = (int)(20 - u * 15);
                    g = (int)(170 - u * 115);
                    b = (int)(255 - u * 90);
                }
            } else if (mode == 1) {
                if (t < 0.40f) {
                    float u = t * (1.0f / 0.40f);
                    r = 255;
                    g = (int)(185 - u * 95);
                    b = (int)(35 - u * 30);
                } else {
                    float u = (t - 0.40f) * (1.0f / 0.60f);
                    r = (int)(255 - u * 115);
                    g = (int)(90 - u * 75);
                    b = 5;
                }
            } else if (mode == 2) {
                if (t < 0.38f) {
                    float u = t * (1.0f / 0.38f);
                    r = (int)(60 - u * 35);
                    g = (int)(245 - u * 90);
                    b = (int)(195 + u * 45);
                } else {
                    float u = (t - 0.38f) * (1.0f / 0.62f);
                    r = (int)(25 + u * 45);
                    g = (int)(155 - u * 115);
                    b = (int)(240 - u * 85);
                }
            } else {
                if (t < 0.40f) {
                    float u = t * (1.0f / 0.40f);
                    int lum = (int)(210 - u * 45);
                    r = lum; g = lum + 5; b = lum + 15;
                } else {
                    float u = (t - 0.40f) * (1.0f / 0.60f);
                    int lum = (int)(165 - u * 95);
                    r = lum; g = lum + 3; b = lum + 10;
                }
            }
        }
        s_pal[v] = rgb565(r, g, b);
    }
}

static void add_particle(float x, float y, float vx, float vy)
{
    if (s_num_p >= MAX_P) return;
    if (x < 2.0f) x = 2.0f; else if (x > (float)(SW - 2)) x = (float)(SW - 2);
    if (y < 2.0f) y = 2.0f; else if (y > (float)(SH - 2)) y = (float)(SH - 2);

    Particle *p = &s_p[s_num_p++];
    p->x = x;
    p->y = y;
    p->px = x;
    p->py = y;
    p->vx = vx;
    p->vy = vy;
}

static void seed_pool(int count)
{
    if (count > MAX_P) count = MAX_P;
    s_num_p = 0;

    float dx = (float)(SW - 10) * (1.0f / 28.0f);
    float dy = 2.2f;
    for (int i = 0; i < count; i++) {
        int col = i % 28;
        int row = i / 28;
        float jitter = (row & 1) ? (dx * 0.45f) : 0.0f;
        float x = 5.0f + (float)col * dx + jitter + rand_f(-0.3f, 0.3f);
        float y = (float)(SH - 4) - (float)row * dy + rand_f(-0.2f, 0.2f);
        add_particle(x, y, 0.0f, 0.0f);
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

static void update_neopixels(const uint16_t wall_cnt[2][5],
                             const uint16_t wall_kin[2][5],
                             float mag_strength, int mode)
{
    const uint8_t *rmap = s_flip_led ? s_right_flip : s_right_norm;
    const uint8_t *lmap = s_flip_led ? s_left_flip  : s_left_norm;

    float br = 20.0f, bg = 185.0f, bb = 255.0f;
    if (mode == 1)      { br = 255.0f; bg = 85.0f;  bb = 15.0f;  }
    else if (mode == 2) { br = 45.0f;  bg = 245.0f; bb = 195.0f; }
    else if (mode == 3) { br = 190.0f; bg = 205.0f; bb = 230.0f; }

    float m_mix = mag_strength;
    if (m_mix > 1.0f) m_mix = 1.0f;

    for (int side = 0; side < 2; side++) {
        for (int k = 0; k < 5; k++) {
            int led = (side == 0) ? rmap[k] : lmap[k];
            float level = (float)wall_cnt[side][k] * (1.0f / 16.0f);
            if (level > 1.0f) level = 1.0f;
            float splash = (float)wall_kin[side][k] * (1.0f / 8.0f);
            if (splash > 1.0f) splash = 1.0f;

            float glow = level * 0.42f + splash * 0.78f;
            if (glow > 1.0f) glow = 1.0f;

            float tr = (br * (1.0f - m_mix) + 220.0f * m_mix) * glow;
            float tg = (bg * (1.0f - m_mix) + 120.0f * m_mix) * glow;
            float tb = (bb * (1.0f - m_mix) + 255.0f * m_mix) * glow;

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

static JSValue native_fluid_init(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    int count = 260;
    int mode = 0;
    if (argc >= 1) {
        int32_t seed_v = 0;
        if (JS_ToInt32(ctx, &seed_v, argv[0]) == 0 && seed_v != 0) {
            s_rng = (uint32_t)seed_v ^ 0x9E3779B9u;
        }
    }
    if (argc >= 2) {
        int32_t n = 0;
        if (JS_ToInt32(ctx, &n, argv[1]) == 0 && n > 10 && n <= MAX_P) count = n;
    }
    if (argc >= 3) {
        int32_t m = 0;
        if (JS_ToInt32(ctx, &m, argv[2]) == 0) mode = m;
    }

    build_palette(mode);
    seed_pool(count);
    memset(s_prev_vis, 0xFF, sizeof(s_prev_vis));
    memset(s_np_rgb, 0, sizeof(s_np_rgb));
    s_init_us = esp_timer_get_time();
    s_last_mag_us = 0;
    s_mag_cal = 0;
    s_dmx = s_dmy = s_dmz = 0.0f;
    return JS_NewInt32(ctx, s_num_p);
}

static JSValue native_fluid_mode(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    int32_t id = (s_mode + 1) % NUM_MODES;
    if (argc >= 1) JS_ToInt32(ctx, &id, argv[0]);
    build_palette(id);
    return JS_NewInt32(ctx, s_mode);
}

static JSValue native_fluid_redraw(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv)
{
    s_force_full = 1;
    return JS_NewInt32(ctx, 0);
}

static JSValue native_fluid_calibrate(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv)
{
    sample_mag_and_tare(true);
    return JS_NewInt32(ctx, s_mag_cal ? 1 : 0);
}

static JSValue native_fluid_flip_led(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv)
{
    s_flip_led = !s_flip_led;
    return JS_NewInt32(ctx, s_flip_led);
}

static JSValue native_fluid_pour(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    int32_t cx = SW / 2, cy = 8, count = 20;
    if (argc >= 1) JS_ToInt32(ctx, &cx, argv[0]);
    if (argc >= 2) JS_ToInt32(ctx, &cy, argv[1]);
    if (argc >= 3) JS_ToInt32(ctx, &count, argv[2]);

    int before = s_num_p;
    for (int i = 0; i < count && s_num_p < MAX_P; i++) {
        add_particle((float)cx + rand_f(-3.5f, 3.5f),
                     (float)cy + rand_f(-2.5f, 2.5f),
                     rand_f(-10.0f, 10.0f),
                     rand_f(-4.0f, 8.0f));
    }
    return JS_NewInt32(ctx, s_num_p - before);
}

static inline void splat_cell(int x, int y, uint8_t add_rho, uint8_t add_spd)
{
    if ((unsigned)x >= SW || (unsigned)y >= SH) return;
    int idx = y * SW + x;
    int r = (int)s_field[idx] + add_rho;
    s_field[idx] = (uint8_t)(r > 255 ? 255 : r);
    int s = (int)s_speed[idx] + add_spd;
    s_speed[idx] = (uint8_t)(s > 255 ? 255 : s);
}

static JSValue native_fluid_step(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    int64_t t0 = esp_timer_get_time();
    uint16_t *fb = js_display_framebuffer();
    int w = js_display_width();
    if (!fb) return JS_NewInt32(ctx, -1);
    if (s_mode < 0) build_palette(0);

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
    if (mx_pull > 1.4f) mx_pull = 1.4f; else if (mx_pull < -1.4f) mx_pull = -1.4f;
    if (my_pull > 1.4f) my_pull = 1.4f; else if (my_pull < -1.4f) my_pull = -1.4f;
    if (mz_swirl > 1.3f) mz_swirl = 1.3f; else if (mz_swirl < -1.3f) mz_swirl = -1.3f;
    float mag_dist = (fabsf(s_dmx) + fabsf(s_dmy) + fabsf(s_dmz)) * (1.0f / 500.0f);
    int swirl_active = (fabsf(mz_swirl) > 0.25f) ? 1 : 0;

    /* Per-mode fluid tuning */
    float grav_scale = (s_mode == 3) ? 165.0f : (s_mode == 1 ? 85.0f : 125.0f);
    float damping    = (s_mode == 1) ? 0.960f : (s_mode == 2 ? 0.996f : 0.990f);
    float stiff      = (s_mode == 3) ? 0.20f  : (s_mode == 1 ? 0.12f  : 0.16f);
    float rho0       = (s_mode == 1) ? 2.4f   : 2.1f;
    float k_near     = 0.22f;
    float visc       = (s_mode == 1) ? 0.08f  : 0.025f;

    const int SUBS = 2;
    const float VMAX = 65.0f;
    int n = s_num_p;

    for (int sub = 0; sub < SUBS; sub++) {
        /* 1. Forces & predict positions */
        for (int i = 0; i < n; i++) {
            Particle *p = &s_p[i];
            float fx = grav_x + mx_pull;
            float fy = grav_y + my_pull;
            if (swirl_active) {
                float rx = (p->x - (float)(SW / 2)) * (1.0f / 28.0f);
                float ry = (p->y - (float)(SH / 2)) * (1.0f / 28.0f);
                fx -= ry * mz_swirl;
                fy += rx * mz_swirl;
            }
            p->vx = p->vx * damping + fx * grav_scale * DT_SUB;
            p->vy = p->vy * damping + fy * grav_scale * DT_SUB;
            if (shake && (xorshift32() & 7u) == 0) {
                p->vx += rand_f(-30.0f, 30.0f);
                p->vy += rand_f(-30.0f, 30.0f);
            }
            if (p->vx > VMAX) p->vx = VMAX; else if (p->vx < -VMAX) p->vx = -VMAX;
            if (p->vy > VMAX) p->vy = VMAX; else if (p->vy < -VMAX) p->vy = -VMAX;

            p->px = p->x;
            p->py = p->y;
            p->x += p->vx * DT_SUB;
            p->y += p->vy * DT_SUB;

            if (p->x < 1.5f) p->x = 1.5f; else if (p->x > (float)SW - 1.5f) p->x = (float)SW - 1.5f;
            if (p->y < 1.5f) p->y = 1.5f; else if (p->y > (float)SH - 1.5f) p->y = (float)SH - 1.5f;
        }

        /* 2. Build spatial hash */
        memset(s_head, -1, sizeof(s_head));
        for (int i = 0; i < n; i++) {
            int gx0 = (int)(s_p[i].x * INV_H);
            int gy0 = (int)(s_p[i].y * INV_H);
            if (gx0 < 0) gx0 = 0; else if (gx0 >= GW) gx0 = GW - 1;
            if (gy0 < 0) gy0 = 0; else if (gy0 >= GH) gy0 = GH - 1;
            int cell = gy0 * GW + gx0;
            s_next[i] = s_head[cell];
            s_head[cell] = (int16_t)i;
            s_rho[i] = 0.0f;
            s_rhon[i] = 0.0f;
        }

        /* 3. Symmetric density pass (pairs j > i) */
        for (int i = 0; i < n; i++) {
            float xi = s_p[i].x, yi = s_p[i].y;
            int gx0 = (int)(xi * INV_H);
            int gy0 = (int)(yi * INV_H);
            int x0 = gx0 > 0 ? gx0 - 1 : 0;
            int x1 = gx0 + 1 < GW ? gx0 + 1 : GW - 1;
            int y0 = gy0 > 0 ? gy0 - 1 : 0;
            int y1 = gy0 + 1 < GH ? gy0 + 1 : GH - 1;

            for (int gyi = y0; gyi <= y1; gyi++) {
                for (int gxi = x0; gxi <= x1; gxi++) {
                    int j = s_head[gyi * GW + gxi];
                    while (j >= 0) {
                        if (j > i) {
                            float dx = s_p[j].x - xi;
                            float dy = s_p[j].y - yi;
                            float r2 = dx * dx + dy * dy;
                            if (r2 < H2 && r2 > 0.0025f) {
                                float inv_r = fast_inv_sqrt(r2);
                                float r = r2 * inv_r;
                                float q = 1.0f - r * INV_H;
                                if (q > 0.0f) {
                                    float q2 = q * q;
                                    float q3 = q2 * q;
                                    s_rho[i]  += q2; s_rho[j]  += q2;
                                    s_rhon[i] += q3; s_rhon[j] += q3;
                                }
                            }
                        }
                        j = s_next[j];
                    }
                }
            }
        }

        for (int i = 0; i < n; i++) {
            float p = stiff * (s_rho[i] - rho0);
            if (p < -0.025f) p = -0.025f;
            s_press[i]  = p;
            s_pressn[i] = k_near * s_rhon[i];
        }

        /* 4. Symmetric double-density displacement + XSPH viscosity */
        for (int i = 0; i < n; i++) {
            Particle *pi = &s_p[i];
            int gx0 = (int)(pi->x * INV_H);
            int gy0 = (int)(pi->y * INV_H);
            int x0 = gx0 > 0 ? gx0 - 1 : 0;
            int x1 = gx0 + 1 < GW ? gx0 + 1 : GW - 1;
            int y0 = gy0 > 0 ? gy0 - 1 : 0;
            int y1 = gy0 + 1 < GH ? gy0 + 1 : GH - 1;

            for (int gyi = y0; gyi <= y1; gyi++) {
                for (int gxi = x0; gxi <= x1; gxi++) {
                    int j = s_head[gyi * GW + gxi];
                    while (j >= 0) {
                        if (j > i) {
                            Particle *pj = &s_p[j];
                            float dx = pj->x - pi->x;
                            float dy = pj->y - pi->y;
                            float r2 = dx * dx + dy * dy;
                            if (r2 < H2) {
                                if (r2 < 0.0025f) {
                                    pi->x -= 0.08f; pj->x += 0.08f;
                                } else {
                                    float inv_r = fast_inv_sqrt(r2);
                                    float r = r2 * inv_r;
                                    float q = 1.0f - r * INV_H;
                                    if (q > 0.0f) {
                                        float dm = (s_press[i] + s_press[j]) * 0.5f * q
                                                 + (s_pressn[i] + s_pressn[j]) * 0.5f * (q * q);
                                        if (dm > 0.45f) dm = 0.45f;
                                        float ux = dx * inv_r * dm;
                                        float uy = dy * inv_r * dm;
                                        pi->x -= ux; pi->y -= uy;
                                        pj->x += ux; pj->y += uy;

                                        /* Smooth relative velocity slightly along pair axis (viscosity) */
                                        float imp = visc * q;
                                        float dvx = (pj->vx - pi->vx) * imp;
                                        float dvy = (pj->vy - pi->vy) * imp;
                                        pi->vx += dvx; pi->vy += dvy;
                                        pj->vx -= dvx; pj->vy -= dvy;
                                    }
                                }
                            }
                        }
                        j = s_next[j];
                    }
                }
            }
        }

        /* 5. Boundary constraints + position-based velocity update */
        for (int i = 0; i < n; i++) {
            Particle *p = &s_p[i];
            if (p->x < 1.2f) p->x = 1.2f; else if (p->x > (float)SW - 1.2f) p->x = (float)SW - 1.2f;
            if (p->y < 1.2f) p->y = 1.2f; else if (p->y > (float)SH - 1.2f) p->y = (float)SH - 1.2f;

            p->vx = (p->x - p->px) * INV_DT_SUB;
            p->vy = (p->y - p->py) * INV_DT_SUB;
            if (p->vx > VMAX) p->vx = VMAX; else if (p->vx < -VMAX) p->vx = -VMAX;
            if (p->vy > VMAX) p->vy = VMAX; else if (p->vy < -VMAX) p->vy = -VMAX;
        }
    }

    /* 6. Splat smooth density & speed onto 80x60 surface + collect wall NeoPixel stats */
    memset(s_field, 0, sizeof(s_field));
    memset(s_speed, 0, sizeof(s_speed));
    uint16_t wall_cnt[2][5], wall_kin[2][5];
    memset(wall_cnt, 0, sizeof(wall_cnt));
    memset(wall_kin, 0, sizeof(wall_kin));

    for (int i = 0; i < n; i++) {
        Particle *p = &s_p[i];
        int cx = (int)p->x;
        int cy = (int)p->y;
        float spd = fabsf(p->vx) + fabsf(p->vy);
        int sp_i = (int)(spd * 0.45f);
        if (sp_i > 48) sp_i = 48;

        splat_cell(cx,     cy,     76, (uint8_t)sp_i);
        splat_cell(cx - 1, cy,     44, (uint8_t)(sp_i >> 1));
        splat_cell(cx + 1, cy,     44, (uint8_t)(sp_i >> 1));
        splat_cell(cx,     cy - 1, 44, (uint8_t)(sp_i >> 1));
        splat_cell(cx,     cy + 1, 44, (uint8_t)(sp_i >> 1));
        splat_cell(cx - 1, cy - 1, 22, 0);
        splat_cell(cx + 1, cy - 1, 22, 0);
        splat_cell(cx - 1, cy + 1, 22, 0);
        splat_cell(cx + 1, cy + 1, 22, 0);

        if (cx < 12 || cx >= SW - 12) {
            int b_y = (cy * 5) / SH;
            if (b_y < 0) b_y = 0; else if (b_y > 4) b_y = 4;
            int side = (cx < 12) ? 1 : 0;
            wall_cnt[side][b_y]++;
            if (spd > 14.0f) wall_kin[side][b_y]++;
        }
    }

    /* 7. Render 4x4 metaball fluid surface + row-band dirty flushRect */
    uint8_t row_min_x[SH];
    int8_t  row_max_x[SH];

    for (int y = 0; y < SH; y++) {
        int row = y * SW;
        uint8_t rmin = SW;
        int8_t  rmax = -1;

        uint16_t *fb0 = fb + (y * SCALE) * w;
        uint16_t *fb1 = fb0 + w;
        uint16_t *fb2 = fb1 + w;
        uint16_t *fb3 = fb2 + w;

        for (int x = 0; x < SW; x++) {
            int idx = row + x;
            uint8_t dens = s_field[idx];
            uint8_t vis = 0;
            if (dens >= 20) {
                int crest = (dens < 96) ? ((int)s_speed[idx] * 2) : ((int)s_speed[idx] >> 1);
                int v = (int)dens + crest;
                if (v > 255) v = 255;
                vis = (uint8_t)v;
            }

            if (!s_force_full && vis == s_prev_vis[idx]) continue;
            s_prev_vis[idx] = vis;
            if ((uint8_t)x < rmin) rmin = (uint8_t)x;
            if ((int8_t)x > rmax)  rmax = (int8_t)x;

            uint16_t c = s_pal[vis];
            int fx = x * SCALE;
            fb0[fx] = c; fb0[fx + 1] = c; fb0[fx + 2] = c; fb0[fx + 3] = c;
            fb1[fx] = c; fb1[fx + 1] = c; fb1[fx + 2] = c; fb1[fx + 3] = c;
            fb2[fx] = c; fb2[fx + 1] = c; fb2[fx + 2] = c; fb2[fx + 3] = c;
            fb3[fx] = c; fb3[fx + 1] = c; fb3[fx + 2] = c; fb3[fx + 3] = c;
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
            /* Scale = 4 -> rx & rw are always multiples of 4 (32-bit aligned for DMA) */
            js_display_hw_flush_rect(min_x * SCALE, by0 * SCALE,
                                     (max_x - min_x + 1) * SCALE,
                                     (by1 - by0 + 1) * SCALE);
        }
    }

    update_neopixels(wall_cnt, wall_kin, mag_dist, s_mode);

    uint32_t dt_us = (uint32_t)(esp_timer_get_time() - t0);
    s_stats[0] = (int32_t)(grav_x * 1000.0f);
    s_stats[1] = (int32_t)(grav_y * 1000.0f);
    s_stats[2] = (int32_t)s_dmx;
    s_stats[3] = (int32_t)s_dmy;
    s_stats[4] = (int32_t)s_dmz;
    s_stats[5] = (int32_t)s_mode;
    s_stats[6] = (int32_t)s_num_p;
    s_stats[7] = (int32_t)dt_us;

    return JS_NewInt32(ctx, n);
}

static JSValue native_fluid_stat(JSContext *ctx, JSValueConst this_val,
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
                      JS_NewCFunction(ctx, native_fluid_init, "init", 3));
    JS_SetPropertyStr(ctx, mod, "step",
                      JS_NewCFunction(ctx, native_fluid_step, "step", 1));
    JS_SetPropertyStr(ctx, mod, "stat",
                      JS_NewCFunction(ctx, native_fluid_stat, "stat", 1));
    JS_SetPropertyStr(ctx, mod, "mode",
                      JS_NewCFunction(ctx, native_fluid_mode, "mode", 1));
    JS_SetPropertyStr(ctx, mod, "redraw",
                      JS_NewCFunction(ctx, native_fluid_redraw, "redraw", 0));
    JS_SetPropertyStr(ctx, mod, "calibrate",
                      JS_NewCFunction(ctx, native_fluid_calibrate, "calibrate", 0));
    JS_SetPropertyStr(ctx, mod, "flipLed",
                      JS_NewCFunction(ctx, native_fluid_flip_led, "flipLed", 0));
    JS_SetPropertyStr(ctx, mod, "pour",
                      JS_NewCFunction(ctx, native_fluid_pour, "pour", 3));
    return mod;
}
