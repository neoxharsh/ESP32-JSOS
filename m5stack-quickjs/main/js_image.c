/*
 * M5Stack QuickJS OS — Image decoding & framebuffer blitting (js_image)
 *
 * Decodes JPEG (baseline & progressive), PNG, BMP, and GIF via stb_image
 * using PSRAM allocations first, checks dimensions before allocation, and
 * blits aspect-fitted or 1:1 RGB565 pixels straight into the display's
 * PSRAM framebuffer (works even while SPI2 is handed over to microSD).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_log.h"
#include "esp_heap_caps.h"

#include "js_image.h"
#include "js_display.h"

static const char *TAG = "js-image";

#define IMG_FILE_MAX   (512 * 1024)
#define IMG_PIXELS_MAX (1280 * 960)
#define IMG_PSRAM_HEADROOM (256 * 1024)

static void *img_malloc(size_t sz)
{
    size_t n = sz ? sz : 1;
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = heap_caps_malloc(n, MALLOC_CAP_8BIT);
    return p;
}

static void *img_realloc(void *p, size_t newsz)
{
    size_t n = newsz ? newsz : 1;
    void *r = heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!r) r = heap_caps_realloc(p, n, MALLOC_CAP_8BIT);
    return r;
}

#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#define STBI_MALLOC(sz)        img_malloc(sz)
#define STBI_REALLOC(p, newsz) img_realloc(p, newsz)
#define STBI_FREE(p)           heap_caps_free(p)
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

static JSValue make_err(JSContext *ctx, int w, int h, const char *msg)
{
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "ok", JS_FALSE);
    if (w > 0) JS_SetPropertyStr(ctx, o, "w", JS_NewInt32(ctx, w));
    if (h > 0) JS_SetPropertyStr(ctx, o, "h", JS_NewInt32(ctx, h));
    JS_SetPropertyStr(ctx, o, "error", JS_NewString(ctx, msg ? msg : "decode failed"));
    return o;
}

static uint8_t *load_file_psram(const char *path, size_t *out_len, const char **err_out)
{
    char full[192];
    if (path[0] == '/') snprintf(full, sizeof(full), "%s", path);
    else                snprintf(full, sizeof(full), "/storage/%s", path);

    FILE *f = fopen(full, "rb");
    if (!f) { *err_out = "cannot open file"; return NULL; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > IMG_FILE_MAX) {
        fclose(f);
        *err_out = (sz <= 0) ? "empty file" : "file too large (>512 KB)";
        return NULL;
    }
    uint8_t *buf = img_malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        *err_out = "oom reading file";
        return NULL;
    }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (n != (size_t)sz) {
        heap_caps_free(buf);
        *err_out = "short file read";
        return NULL;
    }
    *out_len = n;
    return buf;
}

static inline uint16_t rgb_to_565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static inline uint16_t blend_565(uint16_t dst, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    if (a == 0) return dst;
    if (a == 255) return rgb_to_565(r, g, b);
    uint8_t dr = (uint8_t)(((dst >> 11) & 0x1F) * 255 / 31);
    uint8_t dg = (uint8_t)(((dst >> 5) & 0x3F) * 255 / 63);
    uint8_t db = (uint8_t)((dst & 0x1F) * 255 / 31);
    uint16_t inv = (uint16_t)(255 - a);
    uint8_t rr = (uint8_t)((r * a + dr * inv) / 255);
    uint8_t rg = (uint8_t)((g * a + dg * inv) / 255);
    uint8_t rb = (uint8_t)((b * a + db * inv) / 255);
    return rgb_to_565(rr, rg, rb);
}

JSValue js_display_draw_image(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 1) return JS_ThrowTypeError(ctx, "display.drawImage(src, x?, y?, maxW?, maxH?, fit?)");

    uint16_t *fb = js_display_framebuffer();
    int disp_w = js_display_width();
    int disp_h = js_display_height();
    if (!fb) return make_err(ctx, 0, 0, "display not ready");

    int32_t x = 0, y = 0, max_w = disp_w, max_h = disp_h;
    int fit = 1;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) JS_ToInt32(ctx, &x, argv[1]);
    if (argc >= 3 && !JS_IsUndefined(argv[2])) JS_ToInt32(ctx, &y, argv[2]);
    if (argc >= 4 && !JS_IsUndefined(argv[3])) JS_ToInt32(ctx, &max_w, argv[3]);
    if (argc >= 5 && !JS_IsUndefined(argv[4])) JS_ToInt32(ctx, &max_h, argv[4]);
    if (argc >= 6 && !JS_IsUndefined(argv[5])) fit = JS_ToBool(ctx, argv[5]);
    if (max_w <= 0 || max_h <= 0) return make_err(ctx, 0, 0, "invalid target box");

    uint8_t *owned_raw = NULL;
    JSValue ab_holder = JS_UNDEFINED;
    const uint8_t *raw = NULL;
    size_t raw_len = 0;

    if (JS_IsString(argv[0])) {
        const char *path = JS_ToCString(ctx, argv[0]);
        if (!path) return JS_EXCEPTION;
        const char *ferr = NULL;
        owned_raw = load_file_psram(path, &raw_len, &ferr);
        JS_FreeCString(ctx, path);
        if (!owned_raw) return make_err(ctx, 0, 0, ferr);
        raw = owned_raw;
    } else {
        raw = JS_GetArrayBuffer(ctx, &raw_len, argv[0]);
        if (!raw) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            size_t off = 0, len = 0;
            ab_holder = JS_GetTypedArrayBuffer(ctx, argv[0], &off, &len, NULL);
            if (JS_IsException(ab_holder)) {
                JS_FreeValue(ctx, ab_holder);
                return JS_ThrowTypeError(ctx, "drawImage: expected path, ArrayBuffer, or TypedArray");
            }
            size_t ab_sz = 0;
            uint8_t *ab_ptr = JS_GetArrayBuffer(ctx, &ab_sz, ab_holder);
            if (!ab_ptr || off + len > ab_sz) {
                JS_FreeValue(ctx, ab_holder);
                return make_err(ctx, 0, 0, "bad typed array");
            }
            raw = ab_ptr + off;
            raw_len = len;
        }
    }

    int src_w = 0, src_h = 0, comp = 0;
    if (!stbi_info_from_memory(raw, (int)raw_len, &src_w, &src_h, &comp)) {
        if (owned_raw) heap_caps_free(owned_raw);
        if (!JS_IsUndefined(ab_holder)) JS_FreeValue(ctx, ab_holder);
        return make_err(ctx, 0, 0, stbi_failure_reason());
    }

    int req_comp = (comp == 4 || comp == 2) ? 4 : 3;
    uint64_t pixels = (uint64_t)src_w * (uint64_t)src_h;
    size_t need = (size_t)(pixels * (uint64_t)req_comp);
    size_t avail = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    if (src_w <= 0 || src_h <= 0 || pixels > IMG_PIXELS_MAX ||
        need + IMG_PSRAM_HEADROOM > avail) {
        if (owned_raw) heap_caps_free(owned_raw);
        if (!JS_IsUndefined(ab_holder)) JS_FreeValue(ctx, ab_holder);
        return make_err(ctx, src_w, src_h, "image dimensions exceed free PSRAM");
    }

    int dec_w = 0, dec_h = 0, dec_comp = 0;
    uint8_t *px = stbi_load_from_memory(raw, (int)raw_len, &dec_w, &dec_h, &dec_comp, req_comp);
    if (owned_raw) heap_caps_free(owned_raw);
    if (!JS_IsUndefined(ab_holder)) JS_FreeValue(ctx, ab_holder);

    if (!px) {
        ESP_LOGW(TAG, "stbi_load failed (%dx%d): %s", src_w, src_h, stbi_failure_reason());
        return make_err(ctx, src_w, src_h, stbi_failure_reason());
    }

    int drawn_w = dec_w;
    int drawn_h = dec_h;
    int dst_x = x;
    int dst_y = y;

    if (fit) {
        if (dec_w * max_h > dec_h * max_w) {
            drawn_w = max_w;
            drawn_h = (dec_h * max_w) / dec_w;
        } else {
            drawn_h = max_h;
            drawn_w = (dec_w * max_h) / dec_h;
        }
        if (drawn_w < 1) drawn_w = 1;
        if (drawn_h < 1) drawn_h = 1;
        dst_x = x + (max_w - drawn_w) / 2;
        dst_y = y + (max_h - drawn_h) / 2;
    } else {
        if (drawn_w > max_w) drawn_w = max_w;
        if (drawn_h > max_h) drawn_h = max_h;
    }

    for (int row = 0; row < drawn_h; row++) {
        int fb_y = dst_y + row;
        if (fb_y < 0 || fb_y >= disp_h) continue;
        int sy = fit ? (row * dec_h) / drawn_h : row;
        const uint8_t *srow = px + (size_t)sy * (size_t)dec_w * (size_t)req_comp;
        uint16_t *drow = fb + fb_y * disp_w;

        for (int col = 0; col < drawn_w; col++) {
            int fb_x = dst_x + col;
            if (fb_x < 0 || fb_x >= disp_w) continue;
            int sx = fit ? (col * dec_w) / drawn_w : col;
            const uint8_t *sp = srow + (size_t)sx * (size_t)req_comp;
            if (req_comp == 4) {
                drow[fb_x] = blend_565(drow[fb_x], sp[0], sp[1], sp[2], sp[3]);
            } else {
                drow[fb_x] = rgb_to_565(sp[0], sp[1], sp[2]);
            }
        }
    }

    stbi_image_free(px);

    JSValue out = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, out, "ok", JS_TRUE);
    JS_SetPropertyStr(ctx, out, "w", JS_NewInt32(ctx, dec_w));
    JS_SetPropertyStr(ctx, out, "h", JS_NewInt32(ctx, dec_h));
    JS_SetPropertyStr(ctx, out, "drawnW", JS_NewInt32(ctx, drawn_w));
    JS_SetPropertyStr(ctx, out, "drawnH", JS_NewInt32(ctx, drawn_h));
    return out;
}
