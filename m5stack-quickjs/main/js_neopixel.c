/*
 * M5Stack QuickJS OS — NeoPixel / WS2812 / SK6812 (js_neopixel)
 *
 * Driven with the proven M5Unified recipe (LedBus_RMT, MIT):
 *   - RMT TX channel, 10 MHz resolution, queue depth 4
 *   - **rmt_enable() after channel creation** — without it rmt_transmit()
 *     silently queues transactions that never start (returns ESP_OK!), and
 *     once the queue fills it BLOCKS forever. This was our "LEDs dark +
 *     app can't be exited" bug (Dec 12).
 *   - Custom encoder: bytes encoder + explicit 280 µs LOW reset code
 *   - Timing 300/900/900/300 ns (M5Unified defaults for SK6812 bars)
 *   - Pin normalized to push-pull output before channel creation (the RMT
 *     driver does not clear a stale open-drain pad flag; the Fire's bar is
 *     proven to work push-pull — verified against the factory firmware)
 *
 *   neopixel.setup(gpio, num, brightness?, openDrain?)
 *   neopixel.setPixel(i, r, g, b) / fill(r,g,b) / clear()
 *   neopixel.show()      -> true sent, false = previous frame still going
 *                           (NEVER blocks — drop the frame instead)
 *   neopixel.count() / neopixel.brightness(0..255)
 *   neopixel.colorOrder("GRB"|"BGR"|"BRG"|...) -> current order or true
 *   neopixel.progress(pct, r?, g?, b?, bgR?, bgG?, bgB?) -> bool
 */

#include <string.h>
#include <stddef.h>
#include <ctype.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "js_neopixel.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-neopixel";

#define NP_RESOLUTION_HZ   10000000   /* 100 ns ticks */
/* M5Unified SK6812 timing: T0H=300ns T0L=900ns T1H=900ns T1L=300ns */
#define NP_T0H   3
#define NP_T0L   9
#define NP_T1H   9
#define NP_T1L   3
#define NP_RESET_US 280

static rmt_channel_handle_t s_chan = NULL;
static rmt_encoder_handle_t s_encoder = NULL;
static uint8_t *s_buf = NULL;      /* wire-order bytes, internal RAM */
static int s_num = 0;
static int s_brightness = 255;
static SemaphoreHandle_t s_buf_lock = NULL;   /* JS loop <-> httpd task */

/* Default Fire bar geometry for lazy-init callers (progress / web setter). */
#define FIRE_NP_GPIO   15
#define FIRE_NP_NUM    10
#define FIRE_NP_BRIGHT 140

/* Wire color order (default "GRB" for M5Stack Fire SK6812 bar; override via neopixel.colorOrder(...)). */
static char s_order[4] = "GRB";

static int np_apply(int v);

/* Map semantic (r, g, b) onto the 3 wire bytes per s_order. */
static void np_put(uint8_t dst[3], int r, int g, int b)
{
    for (int j = 0; j < 3; j++) {
        char c = s_order[j];
        dst[j] = (c == 'R') ? (uint8_t)np_apply(r) :
                 (c == 'G') ? (uint8_t)np_apply(g) :
                              (uint8_t)np_apply(b);
    }
}

/* Transmit s_buf non-blocking. Caller holds s_buf_lock. */
static esp_err_t np_transmit_locked(void)
{
    rmt_transmit_config_t tcfg = {
        .loop_count = 0,
        .flags = {
            .eot_level = 0,
            .queue_nonblocking = 1,   /* never block the caller */
        },
    };
    return rmt_transmit(s_chan, s_encoder, s_buf, (size_t)s_num * 3, &tcfg);
}

/* ------------------------------------------------------------------ */
/* LED strip encoder: bytes + explicit reset code (M5Unified design)   */
/* ------------------------------------------------------------------ */

typedef struct {
    rmt_encoder_t base;
    rmt_encoder_t *bytes_encoder;
    rmt_encoder_t *copy_encoder;
    int state;
    rmt_symbol_word_t reset_code;
} led_strip_encoder_t;

#define container_of(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))

static size_t rmt_encode_led_strip(rmt_encoder_t *encoder, rmt_channel_handle_t channel,
                                   const void *primary_data, size_t data_size,
                                   rmt_encode_state_t *ret_state)
{
    led_strip_encoder_t *led = container_of(encoder, led_strip_encoder_t, base);
    rmt_encode_state_t session_state = RMT_ENCODING_RESET;
    rmt_encode_state_t state = RMT_ENCODING_RESET;
    size_t encoded_symbols = 0;

    switch (led->state) {
    case 0: /* send RGB data */
        encoded_symbols += led->bytes_encoder->encode(led->bytes_encoder, channel,
                                                      primary_data, data_size, &session_state);
        if (session_state & RMT_ENCODING_COMPLETE) led->state = 1;
        if (session_state & RMT_ENCODING_MEM_FULL) {
            state = (rmt_encode_state_t)(state | RMT_ENCODING_MEM_FULL);
            goto out;
        }
        /* fall-through */
    case 1: /* send reset code */
        encoded_symbols += led->copy_encoder->encode(led->copy_encoder, channel,
                                                     &led->reset_code,
                                                     sizeof(led->reset_code), &session_state);
        if (session_state & RMT_ENCODING_COMPLETE) {
            led->state = RMT_ENCODING_RESET;
            state = (rmt_encode_state_t)(state | RMT_ENCODING_COMPLETE);
        }
        if (session_state & RMT_ENCODING_MEM_FULL) {
            state = (rmt_encode_state_t)(state | RMT_ENCODING_MEM_FULL);
            goto out;
        }
    }
out:
    *ret_state = state;
    return encoded_symbols;
}

static esp_err_t rmt_del_led_strip_encoder(rmt_encoder_t *encoder)
{
    led_strip_encoder_t *led = container_of(encoder, led_strip_encoder_t, base);
    if (led->bytes_encoder) rmt_del_encoder(led->bytes_encoder);
    if (led->copy_encoder) rmt_del_encoder(led->copy_encoder);
    heap_caps_free(led);
    return ESP_OK;
}

static esp_err_t rmt_led_strip_encoder_reset(rmt_encoder_t *encoder)
{
    led_strip_encoder_t *led = container_of(encoder, led_strip_encoder_t, base);
    rmt_encoder_reset(led->bytes_encoder);
    rmt_encoder_reset(led->copy_encoder);
    led->state = RMT_ENCODING_RESET;
    return ESP_OK;
}

static esp_err_t rmt_new_led_strip_encoder(int t0h, int t0l, int t1h, int t1l,
                                           int reset_us, rmt_encoder_handle_t *ret)
{
    if (!ret) return ESP_ERR_INVALID_ARG;
    led_strip_encoder_t *led = heap_caps_malloc(sizeof(*led), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!led) return ESP_ERR_NO_MEM;
    memset(led, 0, sizeof(*led));
    led->base.encode = rmt_encode_led_strip;
    led->base.del = rmt_del_led_strip_encoder;
    led->base.reset = rmt_led_strip_encoder_reset;

    rmt_bytes_encoder_config_t bcfg = {
        .bit0 = { .duration0 = t0h, .level0 = 1, .duration1 = t0l, .level1 = 0 },
        .bit1 = { .duration0 = t1h, .level0 = 1, .duration1 = t1l, .level1 = 0 },
        .flags = { .msb_first = 1 },
    };
    esp_err_t err = rmt_new_bytes_encoder(&bcfg, &led->bytes_encoder);
    if (err != ESP_OK) { heap_caps_free(led); return err; }

    rmt_copy_encoder_config_t ccfg = { 0 };
    err = rmt_new_copy_encoder(&ccfg, &led->copy_encoder);
    if (err != ESP_OK) {
        rmt_del_encoder(led->bytes_encoder);
        heap_caps_free(led);
        return err;
    }

    /* reset: split the LOW period over two symbols (copy encoders emit
     * level0/duration0 then level1/duration1) */
    uint32_t reset_ticks = (uint32_t)reset_us * (NP_RESOLUTION_HZ / 1000000); /* µs -> ticks */
    led->reset_code.level0 = 0;
    led->reset_code.duration0 = reset_ticks / 2;
    led->reset_code.level1 = 0;
    led->reset_code.duration1 = reset_ticks - reset_ticks / 2;
    *ret = &led->base;
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* JS API                                                              */
/* ------------------------------------------------------------------ */

static void np_teardown(void)
{
    if (s_chan) { rmt_tx_wait_all_done(s_chan, 100); }
    if (s_encoder) { rmt_del_encoder(s_encoder); s_encoder = NULL; }
    if (s_chan) {
        rmt_disable(s_chan);
        rmt_del_channel(s_chan);
        s_chan = NULL;
    }
    if (s_buf) { heap_caps_free(s_buf); s_buf = NULL; }
    s_num = 0;
}

/* Hardware init (no JS): buffer + GPIO + RMT channel + encoder + enable.
 * Called with s_buf_lock held by both JS setup() and the web setter. */
static bool np_hw_init(int gpio, int num, int bright, int open_drain)
{
    s_buf = heap_caps_malloc((size_t)num * 3, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_buf) s_buf = heap_caps_malloc((size_t)num * 3, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_buf) {
        ESP_LOGE(TAG, "no memory for %d-LED buffer", num);
        return false;
    }
    memset(s_buf, 0, (size_t)num * 3);

    /* Normalize the pad: push-pull output LOW before RMT takes over
     * (the driver won't clear a stale open-drain flag). */
    gpio_reset_pin((gpio_num_t)gpio);
    gpio_set_direction((gpio_num_t)gpio, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)gpio, 0);

    rmt_tx_channel_config_t ccfg = {
        .gpio_num = (gpio_num_t)gpio,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = NP_RESOLUTION_HZ,
        .mem_block_symbols = 64,
        .trans_queue_depth = 4,
        .flags = {
            .with_dma = 0,
            .io_od_mode = open_drain ? 1 : 0,
        },
    };
    esp_err_t err = rmt_new_tx_channel(&ccfg, &s_chan);
    if (err != ESP_OK) {
        s_chan = NULL;
        heap_caps_free(s_buf); s_buf = NULL;
        ESP_LOGE(TAG, "rmt_new_tx_channel: %s", esp_err_to_name(err));
        return false;
    }

    err = rmt_new_led_strip_encoder(NP_T0H, NP_T0L, NP_T1H, NP_T1L, NP_RESET_US, &s_encoder);
    if (err != ESP_OK) {
        np_teardown();
        ESP_LOGE(TAG, "encoder: %s", esp_err_to_name(err));
        return false;
    }

    /* THE critical step: without ENABLE, rmt_transmit() silently never
     * sends anything (and eventually blocks). */
    err = rmt_enable(s_chan);
    if (err != ESP_OK) {
        np_teardown();
        ESP_LOGE(TAG, "rmt_enable: %s", esp_err_to_name(err));
        return false;
    }

    s_num = num;
    s_brightness = bright < 0 ? 0 : (bright > 255 ? 255 : bright);
    ESP_LOGI(TAG, "strip on GPIO%d: %d LED(s), brightness %d, %s, rmt enabled",
             gpio, num, s_brightness, open_drain ? "open-drain" : "push-pull");
    return true;
}

static JSValue js_np_setup(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int gpio, num;
    int bright = 255;
    int open_drain = 0;   /* Fire bar: push-pull (proven w/ factory fw).
                           * 4th arg = 1 only for special 5V setups. */
    if (argc < 2 || JS_ToInt32(ctx, &gpio, argv[0]) || JS_ToInt32(ctx, &num, argv[1]) ||
        num <= 0 || num > 1024)
        return JS_ThrowTypeError(ctx, "neopixel.setup(gpio, num, brightness?, openDrain?)");
    if (argc >= 3) JS_ToInt32(ctx, &bright, argv[2]);
    if (argc >= 4) JS_ToInt32(ctx, &open_drain, argv[3]);

    np_teardown();

    if (s_buf_lock) xSemaphoreTake(s_buf_lock, portMAX_DELAY);
    bool ok = np_hw_init(gpio, num, bright, open_drain);
    if (s_buf_lock) xSemaphoreGive(s_buf_lock);
    if (!ok) return JS_ThrowTypeError(ctx, "neopixel: init failed (see serial log)");
    return JS_TRUE;
}

static int np_apply(int v)
{
    if (v <= 0) return 0;
    if (v > 255) v = 255;
    int out = (v * s_brightness) / 255;
    return out > 255 ? 255 : out;
}

bool js_np_set_pixel_raw(int idx, int r, int g, int b)
{
    if (!s_buf || idx < 0 || idx >= s_num) return false;
    if (s_buf_lock) xSemaphoreTake(s_buf_lock, portMAX_DELAY);
    uint8_t wire[3];
    np_put(wire, r, g, b);
    s_buf[idx * 3 + 0] = wire[0];
    s_buf[idx * 3 + 1] = wire[1];
    s_buf[idx * 3 + 2] = wire[2];
    if (s_buf_lock) xSemaphoreGive(s_buf_lock);
    return true;
}

bool js_np_fill_raw(int r, int g, int b)
{
    if (!s_buf) return false;
    if (s_buf_lock) xSemaphoreTake(s_buf_lock, portMAX_DELAY);
    uint8_t wire[3];
    np_put(wire, r, g, b);
    for (int i = 0; i < s_num; i++) {
        s_buf[i * 3 + 0] = wire[0];
        s_buf[i * 3 + 1] = wire[1];
        s_buf[i * 3 + 2] = wire[2];
    }
    if (s_buf_lock) xSemaphoreGive(s_buf_lock);
    return true;
}

bool js_np_show_raw(void)
{
    if (!s_buf || !s_chan || !s_encoder) return false;
    if (s_buf_lock) xSemaphoreTake(s_buf_lock, portMAX_DELAY);
    esp_err_t err = np_transmit_locked();
    if (s_buf_lock) xSemaphoreGive(s_buf_lock);
    return err == ESP_OK;
}

static JSValue js_np_set_pixel(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int i, r, g, b;
    if (!s_buf || argc < 4 || JS_ToInt32(ctx, &i, argv[0]) || JS_ToInt32(ctx, &r, argv[1]) ||
        JS_ToInt32(ctx, &g, argv[2]) || JS_ToInt32(ctx, &b, argv[3]) ||
        i < 0 || i >= s_num)
        return JS_ThrowTypeError(ctx, "neopixel.setPixel(i, r, g, b)");
    if (s_buf_lock) xSemaphoreTake(s_buf_lock, portMAX_DELAY);
    uint8_t wire[3];
    np_put(wire, r, g, b);
    s_buf[i * 3 + 0] = wire[0];
    s_buf[i * 3 + 1] = wire[1];
    s_buf[i * 3 + 2] = wire[2];
    if (s_buf_lock) xSemaphoreGive(s_buf_lock);
    return JS_UNDEFINED;
}

static JSValue js_np_fill(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int r, g, b;
    if (!s_buf || argc < 3 || JS_ToInt32(ctx, &r, argv[0]) || JS_ToInt32(ctx, &g, argv[1]) ||
        JS_ToInt32(ctx, &b, argv[2]))
        return JS_ThrowTypeError(ctx, "neopixel.fill(r, g, b)");
    if (s_buf_lock) xSemaphoreTake(s_buf_lock, portMAX_DELAY);
    uint8_t wire[3];
    np_put(wire, r, g, b);
    for (int i = 0; i < s_num; i++) {
        s_buf[i * 3 + 0] = wire[0];
        s_buf[i * 3 + 1] = wire[1];
        s_buf[i * 3 + 2] = wire[2];
    }
    if (s_buf_lock) xSemaphoreGive(s_buf_lock);
    return JS_UNDEFINED;
}

static JSValue js_np_clear(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (s_buf) {
        if (s_buf_lock) xSemaphoreTake(s_buf_lock, portMAX_DELAY);
        memset(s_buf, 0, (size_t)s_num * 3);
        if (s_buf_lock) xSemaphoreGive(s_buf_lock);
    }
    return JS_UNDEFINED;
}

static JSValue js_np_show(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_buf || !s_chan || !s_encoder) return JS_FALSE;
    if (s_buf_lock) xSemaphoreTake(s_buf_lock, portMAX_DELAY);
    esp_err_t err = np_transmit_locked();
    if (s_buf_lock) xSemaphoreGive(s_buf_lock);
    if (err == ESP_ERR_NOT_FINISHED || err == ESP_ERR_INVALID_STATE) {
        return JS_FALSE;    /* busy — drop this frame */
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "transmit: %s", esp_err_to_name(err));
        return JS_ThrowTypeError(ctx, "neopixel: transmit failed (%s)", esp_err_to_name(err));
    }
    return JS_TRUE;
}

static JSValue js_np_count(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewInt32(ctx, s_num);
}

static JSValue js_np_brightness(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_ThrowTypeError(ctx, "neopixel.brightness(0..255)");
    int v;
    if (JS_ToInt32(ctx, &v, argv[0])) return JS_ThrowTypeError(ctx, "neopixel.brightness(0..255)");
    s_brightness = v < 0 ? 0 : (v > 255 ? 255 : v);
    return JS_UNDEFINED;
}

static JSValue js_np_color_order(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) {
        char cur[4];
        if (s_buf_lock) xSemaphoreTake(s_buf_lock, portMAX_DELAY);
        memcpy(cur, s_order, sizeof(cur));
        if (s_buf_lock) xSemaphoreGive(s_buf_lock);
        return JS_NewString(ctx, cur);
    }
    const char *o = JS_ToCString(ctx, argv[0]);
    if (!o) return JS_EXCEPTION;
    bool seen[3] = {false, false, false};
    bool ok = (strlen(o) == 3);
    for (int i = 0; ok && i < 3; i++) {
        char uc = (char)toupper((unsigned char)o[i]);
        int idx = (uc == 'R') ? 0 : (uc == 'G') ? 1 : (uc == 'B') ? 2 : -1;
        if (idx < 0 || seen[idx]) {
            ok = false;
            break;
        }
        seen[idx] = true;
    }
    if (ok) {
        if (s_buf_lock) xSemaphoreTake(s_buf_lock, portMAX_DELAY);
        for (int i = 0; i < 3; i++) s_order[i] = (char)toupper((unsigned char)o[i]);
        s_order[3] = '\0';
        if (s_buf_lock) xSemaphoreGive(s_buf_lock);
        ESP_LOGI(TAG, "color order -> %s", s_order);
    }
    JS_FreeCString(ctx, o);
    return ok ? JS_TRUE : JS_ThrowTypeError(ctx, "colorOrder: need a permutation of R,G,B (e.g. \"GRB\")");
}

static int clamp_u8(int v)
{
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

/* neopixel.progress(pct, r?, g?, b?, bgR?, bgG?, bgB?) -> bool
 * Renders a 0..100% progress bar with sub-pixel edge smoothing across the
 * strip and transmits immediately (lazy-inits the Fire bar if needed). */
static JSValue js_np_progress(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    double pct = 0.0;
    if (argc < 1 || JS_ToFloat64(ctx, &pct, argv[0])) {
        return JS_ThrowTypeError(ctx, "neopixel.progress(pct, r?, g?, b?, bgR?, bgG?, bgB?)");
    }
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;

    int32_t fg_r = 0, fg_g = 200, fg_b = 120;
    int32_t bg_r = 0, bg_g = 0, bg_b = 0;
    if (argc >= 4) {
        if (JS_ToInt32(ctx, &fg_r, argv[1]) || JS_ToInt32(ctx, &fg_g, argv[2]) ||
            JS_ToInt32(ctx, &fg_b, argv[3])) {
            return JS_ThrowTypeError(ctx, "neopixel.progress: invalid fg rgb");
        }
        fg_r = clamp_u8(fg_r); fg_g = clamp_u8(fg_g); fg_b = clamp_u8(fg_b);
    }
    if (argc >= 7) {
        if (JS_ToInt32(ctx, &bg_r, argv[4]) || JS_ToInt32(ctx, &bg_g, argv[5]) ||
            JS_ToInt32(ctx, &bg_b, argv[6])) {
            return JS_ThrowTypeError(ctx, "neopixel.progress: invalid bg rgb");
        }
        bg_r = clamp_u8(bg_r); bg_g = clamp_u8(bg_g); bg_b = clamp_u8(bg_b);
    }

    if (s_buf_lock) xSemaphoreTake(s_buf_lock, portMAX_DELAY);
    if (!s_buf) {
        if (!np_hw_init(FIRE_NP_GPIO, FIRE_NP_NUM, FIRE_NP_BRIGHT, 0)) {
            if (s_buf_lock) xSemaphoreGive(s_buf_lock);
            return JS_FALSE;
        }
    }

    double lit = (pct / 100.0) * (double)s_num;
    for (int i = 0; i < s_num; i++) {
        double frac = lit - (double)i;
        if (frac < 0.0) frac = 0.0;
        if (frac > 1.0) frac = 1.0;
        int r = (int)((double)bg_r + ((double)fg_r - (double)bg_r) * frac + 0.5);
        int g = (int)((double)bg_g + ((double)fg_g - (double)bg_g) * frac + 0.5);
        int b = (int)((double)bg_b + ((double)fg_b - (double)bg_b) * frac + 0.5);
        uint8_t wire[3];
        np_put(wire, r, g, b);
        s_buf[i * 3 + 0] = wire[0];
        s_buf[i * 3 + 1] = wire[1];
        s_buf[i * 3 + 2] = wire[2];
    }

    esp_err_t err = np_transmit_locked();
    if (s_buf_lock) xSemaphoreGive(s_buf_lock);
    if (err == ESP_ERR_NOT_FINISHED || err == ESP_ERR_INVALID_STATE) {
        return JS_FALSE;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "progress transmit: %s", esp_err_to_name(err));
        return JS_FALSE;
    }
    return JS_TRUE;
}

void js_neopixel_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);
    if (!s_buf_lock) s_buf_lock = xSemaphoreCreateMutex();

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("setup",      4, js_np_setup),
        JS_CFUNC_DEF("setPixel",   4, js_np_set_pixel),
        JS_CFUNC_DEF("fill",       3, js_np_fill),
        JS_CFUNC_DEF("clear",      0, js_np_clear),
        JS_CFUNC_DEF("show",       0, js_np_show),
        JS_CFUNC_DEF("count",      0, js_np_count),
        JS_CFUNC_DEF("brightness", 1, js_np_brightness),
        JS_CFUNC_DEF("colorOrder", 1, js_np_color_order),
        JS_CFUNC_DEF("progress",   7, js_np_progress),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "neopixel", obj);
}

/* ------------------------------------------------------------------ */
/* Web UI control (httpd task — mutex-protected)                       */
/* ------------------------------------------------------------------ */

bool js_np_web_set(int r, int g, int b)
{
    if (!s_buf_lock) return false;   /* QuickJS not up yet */
    xSemaphoreTake(s_buf_lock, portMAX_DELAY);
    if (!s_buf) {
        /* Lazy-init the Fire bar so web control works before any app runs. */
        if (!np_hw_init(FIRE_NP_GPIO, FIRE_NP_NUM, FIRE_NP_BRIGHT, 0)) {
            xSemaphoreGive(s_buf_lock);
            return false;
        }
    }
    uint8_t wire[3];
    np_put(wire, r, g, b);
    for (int i = 0; i < s_num; i++) {
        s_buf[i * 3 + 0] = wire[0];
        s_buf[i * 3 + 1] = wire[1];
        s_buf[i * 3 + 2] = wire[2];
    }
    esp_err_t err = np_transmit_locked();
    xSemaphoreGive(s_buf_lock);
    return (err == ESP_OK);
}

bool js_np_web_off(void)
{
    if (!s_buf_lock) return false;
    xSemaphoreTake(s_buf_lock, portMAX_DELAY);
    bool ok = false;
    if (s_buf && s_chan && s_encoder) {
        memset(s_buf, 0, (size_t)s_num * 3);
        ok = (np_transmit_locked() == ESP_OK);
    }
    xSemaphoreGive(s_buf_lock);
    return ok;
}