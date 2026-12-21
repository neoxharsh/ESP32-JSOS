/*
 * M5Stack QuickJS OS — Main Entry Point
 *
 * Initializes ESP-IDF subsystems (display, buttons, LittleFS),
 * creates the QuickJS runtime in PSRAM, and boots the default app.
 */

#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"

#include "quickjs.h"
#include "cutils.h"

#include "js_display.h"
#include "js_input.h"
#include "js_app_loader.h"
#include "js_transfer.h"
#include "js_mem.h"
#include "js_i2c.h"
#include "js_spi.h"
#include "js_neopixel.h"
#include "js_imu.h"
#include "js_mag.h"
#include "js_audio.h"
#include "js_power.h"
#include "js_time.h"
#include "js_wifi.h"
#include "js_csi.h"
#include "js_net.h"
#include "js_ble.h"
/* Dec 12 feature batch */
#include "js_watchdog.h"
#include "js_settings.h"
#include "js_mdns.h"
#include "js_repl.h"
#include "js_temp.h"
#include "js_sd.h"
#include "js_fs.h"
#include "js_mqtt.h"
#include "js_crypto.h"
#include "js_native.h"
#include "js_timer.h"
#include "js_service.h"
#include "js_logbuf.h"

static const char *TAG = "m5stack-quickjs";

static JSValue js_m5stack_millis(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue js_m5stack_set_loop(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue js_m5stack_gc(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue js_m5stack_run_app(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue js_m5stack_mem_info(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue js_console_log(JSContext *, JSValueConst, int, JSValueConst *);

/* QuickJS runtime singleton — visible to app_loader for execution */
JSRuntime *g_rt = NULL;
JSContext *g_ctx = NULL;

static void init_quickjs(void) {
    ESP_LOGI(TAG, "Initializing QuickJS runtime...");

    /* Create runtime with the PSRAM-first allocator (js_mem.c): JS heap
     * allocations go to the Fire's 8 MB PSRAM (heap_caps MALLOC_CAP_SPIRAM)
     * and fall back to internal RAM only when PSRAM is exhausted. */
    g_rt = JS_NewRuntime2(&js_mem_quickjs_malloc_funcs, NULL);
    if (!g_rt) {
        ESP_LOGE(TAG, "Failed to create QuickJS runtime");
        abort();
    }
    js_module_loader_init(g_rt);

    /* JS memory limit: as much of the free PSRAM as we can safely use,
     * leaving headroom for the rest of the system (filesystem, Wi-Fi,
     * display buffers, internal-RAM fallback allocations). */
    size_t psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    size_t js_limit = (psram_free > 2 * 1024 * 1024)
                    ? psram_free - (1024 * 1024)   /* leave 1 MB headroom */
                    : psram_free / 2;
    ESP_LOGI(TAG, "PSRAM heap free: %zu bytes — QuickJS memory limit: %zu bytes",
             psram_free, js_limit);
    JS_SetMemoryLimit(g_rt, js_limit);
    JS_SetGCThreshold(g_rt, 512 * 1024);

    g_ctx = JS_NewContext(g_rt);
    if (!g_ctx) {
        ESP_LOGE(TAG, "Failed to create QuickJS context");
        abort();
    }

    /* Register native C bindings */
    js_display_init(g_ctx);
    js_input_init(g_ctx);

    /* Hardware peripheral bindings */
    js_i2c_init(g_ctx);
    js_spi_init(g_ctx);
    js_neopixel_init(g_ctx);
    js_imu_init(g_ctx);
    js_mag_init(g_ctx);
    js_audio_init(g_ctx);
    js_power_init(g_ctx);
    js_time_init(g_ctx);
    js_wifi_init(g_ctx);
    js_csi_init(g_ctx);
    js_net_init(g_ctx);
    js_ble_init(g_ctx);
    /* Dec 12 feature batch */
    js_settings_init_js(g_ctx);
    js_temp_init_js(g_ctx);
    js_watchdog_init_js(g_ctx);
    js_fs_init_js(g_ctx);
    js_sd_init_js(g_ctx);
    js_mqtt_init_js(g_ctx);
    js_crypto_init(g_ctx);
    js_native_init(g_ctx);
    js_timer_init(g_ctx);
    js_service_init(g_ctx);

    /* Also expose a bare 'm5stack' object with millis() etc. */
    JSValue m5stack = JS_NewObject(g_ctx);
    JS_SetPropertyStr(g_ctx, m5stack, "millis",
        JS_NewCFunction(g_ctx, js_m5stack_millis, "millis", 0));
    JS_SetPropertyStr(g_ctx, m5stack, "setLoop",
        JS_NewCFunction(g_ctx, js_m5stack_set_loop, "setLoop", 1));
    JS_SetPropertyStr(g_ctx, m5stack, "gc",
        JS_NewCFunction(g_ctx, js_m5stack_gc, "gc", 0));
    JS_SetPropertyStr(g_ctx, m5stack, "runApp",
        JS_NewCFunction(g_ctx, js_m5stack_run_app, "runApp", 1));
    JS_SetPropertyStr(g_ctx, m5stack, "memInfo",
        JS_NewCFunction(g_ctx, js_m5stack_mem_info, "memInfo", 0));

    JSValue global = JS_GetGlobalObject(g_ctx);
    JS_SetPropertyStr(g_ctx, global, "m5stack", m5stack);

    /* console.log / console.error -> serial monitor */
    JSValue console = JS_NewObject(g_ctx);
    JS_SetPropertyStr(g_ctx, console, "log",
        JS_NewCFunction(g_ctx, js_console_log, "log", 0));
    JS_SetPropertyStr(g_ctx, console, "error",
        JS_NewCFunction(g_ctx, js_console_log, "error", 0));
    JS_SetPropertyStr(g_ctx, global, "console", console);

    JS_FreeValue(g_ctx, global);

    /* Auto-start enabled /storage/services/ scripts, then load launcher/bootApp */
    js_service_boot();
    js_app_boot();
}

/* Called from JS via setLoop() — runs each frame */
static JSValue g_loop_func = JS_UNDEFINED;
/* A loop function replaced from *inside* the running loop must not be freed
 * immediately: the QuickJS call frame does not own a reference to the
 * executing function, so freeing it mid-call corrupts the bytecode (device
 * crash-loops with "invalid opcode"). The free is deferred until the current
 * frame returns (drained in app_loop). */
static JSValue g_loop_pending_free = JS_UNDEFINED;

JSValue js_m5stack_millis(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv) {
    return JS_NewInt32(ctx, esp_timer_get_time() / 1000);
}

JSValue js_m5stack_set_loop(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv) {
    if (!JS_IsFunction(ctx, argv[0])) {
        return JS_ThrowTypeError(ctx, "expected a function");
    }
    JSValue old = g_loop_func;
    g_loop_func = JS_DupValue(ctx, argv[0]);
    if (JS_IsFunction(g_ctx, old)) {
        JS_FreeValue(g_ctx, g_loop_pending_free);
        g_loop_pending_free = old;   /* freed after this frame completes */
    } else {
        JS_FreeValue(g_ctx, old);
    }
    ESP_LOGI(TAG, "JS loop function registered");
    return JS_UNDEFINED;
}

JSValue js_m5stack_gc(JSContext *ctx, JSValueConst this_val,
                       int argc, JSValueConst *argv) {
    JS_RunGC(g_rt);
    return JS_UNDEFINED;
}

/* m5stack.memInfo() — PSRAM / bank-switched / internal heap statistics.
 * See js_mem.c for the field descriptions. */
static JSValue js_m5stack_mem_info(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return js_mem_info(ctx);
}

/* m5stack.runApp(name) — evaluate /storage/apps/<name>.js (or /storage/<name>).
 * The menu (main.js) uses this to launch apps; the app's setLoop() call is
 * intercepted by the menu's JS-level override, so the shell keeps control. */
static bool has_js_ext(const char *name) {
    size_t n = strlen(name);
    return n >= 3 && strcasecmp(name + n - 3, ".js") == 0;
}

static JSValue js_m5stack_run_app(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
    if (argc < 1) return JS_ThrowTypeError(ctx, "runApp(name)");
    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_EXCEPTION;

    bool has_ext = has_js_ext(name);
    char path[320];
    if (has_ext) snprintf(path, sizeof(path), "/storage/apps/%s", name);
    else         snprintf(path, sizeof(path), "/storage/apps/%s.js", name);

    int rc = js_run_app(path);
    if (rc != 0 && !strchr(name, '/')) {
        /* Search one subfolder level under /storage/apps/<dir>/<name>.js */
        DIR *d = opendir("/storage/apps");
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                if (de->d_name[0] == '.') continue;
                char sub[320];
                snprintf(sub, sizeof(sub), "/storage/apps/%s", de->d_name);
                struct stat st;
                if (stat(sub, &st) == 0 && S_ISDIR(st.st_mode)) {
                    if (has_ext) snprintf(path, sizeof(path), "/storage/apps/%s/%s", de->d_name, name);
                    else         snprintf(path, sizeof(path), "/storage/apps/%s/%s.js", de->d_name, name);
                    if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
                        rc = js_run_app(path);
                        break;
                    }
                }
            }
            closedir(d);
        }
    }
    if (rc != 0) {
        /* Fallback: root of storage */
        if (has_ext) snprintf(path, sizeof(path), "/storage/%s", name);
        else         snprintf(path, sizeof(path), "/storage/%s.js", name);
        rc = js_run_app(path);
    }
    JS_FreeCString(ctx, name);

    if (rc != 0) return JS_NewBool(ctx, false);
    return JS_TRUE;   /* success — menu checks `if (!ok ...)`, so we must return a truthy value */
}

/* console.log(...) — logs to the serial monitor */
JSValue js_console_log(JSContext *ctx, JSValueConst this_val,
                       int argc, JSValueConst *argv) {
    char buf[256];
    int len = 0;
    for (int i = 0; i < argc && len < (int)sizeof(buf) - 1; i++) {
        if (i > 0) buf[len++] = ' ';
        const char *s = JS_ToCString(ctx, argv[i]);
        if (!s) { JS_FreeValue(ctx, JS_GetException(ctx)); continue; }
        int n = snprintf(buf + len, sizeof(buf) - len, "%s", s);
        if (n > 0) len += n;
        JS_FreeCString(ctx, s);
    }
    buf[len] = '\0';
    ESP_LOGI("js", "%s", buf);
    js_repl_capture(buf);   /* no-op unless a REPL eval is running */
    return JS_UNDEFINED;
}

void app_loop(void) {
    int64_t loop_t0 = esp_timer_get_time();
    /* Feature-batch services that ride the main loop:
     * - freeze-watchdog heartbeat (reboots if the loop ever stalls)
     * - debounced settings save
     * - TCP REPL: evaluate queued lines on THIS task (QuickJS is
     *   single-threaded — the REPL server task never touches it) */
    js_watchdog_beat();
    js_settings_tick();
    js_repl_poll();
    js_timer_poll(g_ctx);
    js_service_poll(g_ctx);
    js_net_poll(g_ctx);   /* deliver completed net.*Async results */

    /* Process any pending JS jobs (e.g. promises, async callbacks) */
    JSContext *cur_ctx;
    while (1) {
        int ret = JS_ExecutePendingJob(g_rt, &cur_ctx);
        if (ret <= 0) break;
        if (ret < 0) {
            ESP_LOGE(TAG, "Pending job failed");
            /* Dump exception */
            JSValue e = JS_GetException(cur_ctx);
            const char *s = JS_ToCString(cur_ctx, e);
            if (s) { ESP_LOGE(TAG, "  %s", s); JS_FreeCString(cur_ctx, s); }
            JS_FreeValue(cur_ctx, e);
        }
    }

    /* Call the user's loop() function */
    if (JS_IsFunction(g_ctx, g_loop_func)) {
        JSValue ret = JS_Call(g_ctx, g_loop_func, g_loop_func, 0, NULL);
        if (JS_IsException(ret)) {
            ESP_LOGE(TAG, "Loop function threw exception");
            JSValue e = JS_GetException(g_ctx);
            const char *s = JS_ToCString(g_ctx, e);
            if (s) { ESP_LOGE(TAG, "  %s", s); JS_FreeCString(g_ctx, s); }
            JS_FreeValue(g_ctx, e);
        }
        JS_FreeValue(g_ctx, ret);
    }

    /* Safe point to release a loop function replaced during the call above
     * (see g_loop_pending_free). */
    if (JS_IsFunction(g_ctx, g_loop_pending_free)) {
        JS_FreeValue(g_ctx, g_loop_pending_free);
        g_loop_pending_free = JS_UNDEFINED;
    }

    /* Pace to ~60 FPS when idle, without adding extra sleep after slow SPI flushes */
    int64_t elapsed_ms = (esp_timer_get_time() - loop_t0) / 1000;
    if (elapsed_ms < 16) {
        vTaskDelay(pdMS_TO_TICKS(16 - (int)elapsed_ms));
    } else {
        taskYIELD();
    }
}

void app_main(void) {
    /* Log ring buffer FIRST — captures every later log line for the
     * web configurator's live console. */
    js_logbuf_init();

    ESP_LOGI(TAG, "M5Stack QuickJS OS starting...");

    /* Full 8 MB PSRAM: log the memory map and verify the bank-switched
     * (>4 MiB) region before anything else claims memory. */
    js_mem_init();

    /* Initialize NVS (required for WiFi/Bluetooth if needed later) */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    /* Initialize LittleFS storage partition */
    js_storage_init();

    /* Persistent settings (/storage/settings.json) — after storage. */
    js_settings_init();

    /* I2C bus + boot-time device scan (diagnostic log) */
    js_i2c_hw_init();

    js_transfer_start();

    /* mDNS: answer m5fire.local -> current STA IP (updates on connect). */
    js_mdns_init();

    /* Auto-connect Wi-Fi at boot if /storage/wifi.json exists (async). */
    js_wifi_boot_connect();

    /* Initialize display hardware */
    js_display_hw_init();

    /* Initialize input (buttons) */
    js_input_hw_init();

    /* Boot QuickJS and load default app */
    init_quickjs();

    /* Freeze watchdog (arms on the first loop beat) + network REPL. */
    js_watchdog_init();
    js_repl_start();

    ESP_LOGI(TAG, "System ready — running JS apps");

    /* Main loop: process JS + call user's loop() */
    while (1) {
        app_loop();
    }
}
