/*
 * M5Stack QuickJS OS — microSD card (see js_sd.h)
 *
 * Fire SD pins (official M5Stack docs): CS=4, SCK=18, MISO=19, MOSI=23
 * (SCK/MOSI shared with the LCD — hence the handover).
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/unistd.h>
#include <dirent.h>
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "sdmmc_cmd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "js_sd.h"
#include "js_display.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-sd";

#define SD_MOUNT_PATH "/sd"
#define SD_SPI_HOST   SPI2_HOST     /* same host as the LCD */
#define SD_PIN_CS     4
#define SD_PIN_MISO   19
#define SD_PIN_MOSI   23
#define SD_PIN_SCK    18

static sdmmc_card_t *s_card = NULL;
static bool s_mounted = false;
static SemaphoreHandle_t s_lock = NULL;

/* ------------------------------------------------------------------ */
/* Mount / unmount (bus handover)                                      */
/* ------------------------------------------------------------------ */

static bool sd_do_mount(void)
{
    if (s_mounted) return true;

    /* 1. Hand the SPI bus over from the LCD to the SD card. */
    js_display_bus_release();

    spi_bus_config_t bus = {
        .mosi_io_num = SD_PIN_MOSI,
        .miso_io_num = SD_PIN_MISO,
        .sclk_io_num = SD_PIN_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    esp_err_t err = spi_bus_initialize(SD_SPI_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_initialize: %s", esp_err_to_name(err));
        js_display_bus_reinit();
        return false;
    }

    /* 2. Attach the SD device + mount FAT. */
    sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
    dev.host_id = SD_SPI_HOST;
    dev.gpio_cs = (gpio_num_t)SD_PIN_CS;
    dev.gpio_cd = SDSPI_SLOT_NO_CD;
    dev.gpio_wp = SDSPI_SLOT_NO_WP;

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();   /* slot replaced internally */

    esp_vfs_fat_mount_config_t mc = {
        .format_if_mount_failed = false,   /* never auto-format a user card */
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };

    err = esp_vfs_fat_sdspi_mount(SD_MOUNT_PATH, &host, &dev, &mc, &s_card);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SD mount failed: %s (no card? bad FS?) — restoring display",
                 esp_err_to_name(err));
        s_card = NULL;
        spi_bus_free(SD_SPI_HOST);
        js_display_bus_reinit();
        return false;
    }

    s_mounted = true;
    ESP_LOGI(TAG, "SD mounted at %s — DISPLAY PAUSED until sd.unmount()", SD_MOUNT_PATH);
    sdmmc_card_print_info(stdout, s_card);
    return true;
}

static bool sd_do_unmount(void)
{
    if (!s_mounted) return true;
    /* unmount also removes the sdspi device (host deinit_p). */
    esp_err_t err = esp_vfs_fat_sdcard_unmount(SD_MOUNT_PATH, s_card);
    if (err != ESP_OK) ESP_LOGW(TAG, "unmount: %s", esp_err_to_name(err));
    s_card = NULL;
    s_mounted = false;
    spi_bus_free(SD_SPI_HOST);
    js_display_bus_reinit();
    ESP_LOGI(TAG, "SD unmounted — display resumed");
    return err == ESP_OK;
}

/* ------------------------------------------------------------------ */
/* JS API                                                              */
/* ------------------------------------------------------------------ */

static JSValue js_sd_mount(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = sd_do_mount();
    xSemaphoreGive(s_lock);
    return JS_NewBool(ctx, ok);
}

static JSValue js_sd_unmount(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = sd_do_unmount();
    xSemaphoreGive(s_lock);
    return JS_NewBool(ctx, ok);
}

static JSValue js_sd_mounted(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewBool(ctx, s_mounted);
}

static JSValue js_sd_info(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_mounted) return JS_NULL;
    uint64_t total = 0, free_bytes = 0;
    if (esp_vfs_fat_info(SD_MOUNT_PATH, &total, &free_bytes) != ESP_OK) return JS_NULL;
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "totalMB", JS_NewInt32(ctx, (int)(total / (1024 * 1024))));
    JS_SetPropertyStr(ctx, o, "freeMB", JS_NewInt32(ctx, (int)(free_bytes / (1024 * 1024))));
    return o;
}

/* Join a relative SD path onto /sd (accepts leading '/' too). */
static void sd_full(const char *rel, char *out, size_t sz)
{
    if (rel[0] == '/') snprintf(out, sz, "%s", rel);
    else               snprintf(out, sz, "%s/%s", SD_MOUNT_PATH, rel);
}

static JSValue js_sd_list(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_mounted) return JS_NULL;
    const char *rel = (argc >= 1) ? JS_ToCString(ctx, argv[0]) : NULL;
    char dir[192];
    if (rel) { sd_full(rel, dir, sizeof(dir)); JS_FreeCString(ctx, rel); }
    else snprintf(dir, sizeof(dir), "%s", SD_MOUNT_PATH);

    DIR *d = opendir(dir);
    if (!d) return JS_NULL;
    JSValue arr = JS_NewArray(ctx);
    uint32_t idx = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char full[464];   /* dir(192) + '/' + NAME_MAX(255) + slack */
        snprintf(full, sizeof(full), "%s/%s", dir, de->d_name);
        struct stat st;
        bool isdir = (stat(full, &st) == 0) && S_ISDIR(st.st_mode);
        JSValue e = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, e, "name", JS_NewString(ctx, de->d_name));
        JS_SetPropertyStr(ctx, e, "dir", JS_NewBool(ctx, isdir));
        JS_SetPropertyStr(ctx, e, "size", JS_NewInt32(ctx, isdir ? 0 : (int32_t)st.st_size));
        JS_SetPropertyUint32(ctx, arr, idx++, e);
    }
    closedir(d);
    return arr;
}

static JSValue js_sd_read_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_mounted || argc < 1) return JS_NULL;
    const char *rel = JS_ToCString(ctx, argv[0]);
    if (!rel) return JS_NULL;
    char full[192];
    sd_full(rel, full, sizeof(full));
    JS_FreeCString(ctx, rel);

    FILE *f = fopen(full, "rb");
    if (!f) return JS_NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || sz > 262144) { fclose(f); return JS_NULL; }  /* 256 KB cap */
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return JS_NULL; }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[n] = 0;
    JSValue out = JS_NewStringLen(ctx, buf, n);
    free(buf);
    return out;
}

static JSValue js_sd_write_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_mounted || argc < 2) return JS_FALSE;
    const char *rel = JS_ToCString(ctx, argv[0]);
    const char *data = JS_ToCString(ctx, argv[1]);
    if (!rel || !data) { JS_FreeCString(ctx, rel); JS_FreeCString(ctx, data); return JS_FALSE; }
    size_t len = strlen(data);
    char full[192];
    sd_full(rel, full, sizeof(full));
    FILE *f = fopen(full, "wb");
    bool ok = false;
    if (f) { ok = (fwrite(data, 1, len, f) == len); fclose(f); }
    JS_FreeCString(ctx, rel);
    JS_FreeCString(ctx, data);
    return JS_NewBool(ctx, ok);
}

static JSValue js_sd_exists(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_mounted || argc < 1) return JS_FALSE;
    const char *rel = JS_ToCString(ctx, argv[0]);
    if (!rel) return JS_FALSE;
    char full[192];
    sd_full(rel, full, sizeof(full));
    struct stat st;
    bool ok = (stat(full, &st) == 0);
    JS_FreeCString(ctx, rel);
    return JS_NewBool(ctx, ok);
}

static JSValue js_sd_remove(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_mounted || argc < 1) return JS_FALSE;
    const char *rel = JS_ToCString(ctx, argv[0]);
    if (!rel) return JS_FALSE;
    char full[192];
    sd_full(rel, full, sizeof(full));
    struct stat st;
    bool ok;
    if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) ok = (rmdir(full) == 0);
    else                                            ok = (unlink(full) == 0);
    JS_FreeCString(ctx, rel);
    return JS_NewBool(ctx, ok);
}

static JSValue js_sd_mkdir(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_mounted || argc < 1) return JS_FALSE;
    const char *rel = JS_ToCString(ctx, argv[0]);
    if (!rel) return JS_FALSE;
    char full[192];
    sd_full(rel, full, sizeof(full));
    bool ok = (mkdir(full, 0777) == 0);
    JS_FreeCString(ctx, rel);
    return JS_NewBool(ctx, ok);
}

void js_sd_init_js(JSContext *ctx)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    JSValue obj = JS_NewObject(ctx);
    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("mount",     0, js_sd_mount),
        JS_CFUNC_DEF("unmount",   0, js_sd_unmount),
        JS_CFUNC_DEF("mounted",   0, js_sd_mounted),
        JS_CFUNC_DEF("info",      0, js_sd_info),
        JS_CFUNC_DEF("list",      1, js_sd_list),
        JS_CFUNC_DEF("readText",  1, js_sd_read_text),
        JS_CFUNC_DEF("writeText", 2, js_sd_write_text),
        JS_CFUNC_DEF("exists",    1, js_sd_exists),
        JS_CFUNC_DEF("remove",    1, js_sd_remove),
        JS_CFUNC_DEF("mkdir",     1, js_sd_mkdir),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));
    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "sd", obj);
}
