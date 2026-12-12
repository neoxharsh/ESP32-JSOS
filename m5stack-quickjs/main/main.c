/*
 * M5Stack QuickJS OS — Main Entry Point
 *
 * Initializes ESP-IDF subsystems (display, buttons, LittleFS),
 * creates the QuickJS runtime in PSRAM, and boots the default app.
 */

#include <stdio.h>
#include <string.h>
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

static const char *TAG = "m5stack-quickjs";

static JSValue js_m5stack_millis(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue js_m5stack_set_loop(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue js_m5stack_gc(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue js_m5stack_run_app(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue js_console_log(JSContext *, JSValueConst, int, JSValueConst *);

/* QuickJS runtime singleton — visible to app_loader for execution */
JSRuntime *g_rt = NULL;
JSContext *g_ctx = NULL;

static void init_quickjs(void) {
    ESP_LOGI(TAG, "Initializing QuickJS runtime...");

    /* Create runtime — PSRAM will be used for allocations */
    g_rt = JS_NewRuntime();
    if (!g_rt) {
        ESP_LOGE(TAG, "Failed to create QuickJS runtime");
        abort();
    }

    /* Set a generous memory limit (use ~4MB of PSRAM) */
    size_t psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    ESP_LOGI(TAG, "PSRAM available: %zu bytes", psram_free);
    JS_SetMemoryLimit(g_rt, 4 * 1024 * 1024);
    JS_SetGCThreshold(g_rt, 512 * 1024);

    g_ctx = JS_NewContext(g_rt);
    if (!g_ctx) {
        ESP_LOGE(TAG, "Failed to create QuickJS context");
        abort();
    }

    /* Register native C bindings */
    js_display_init(g_ctx);
    js_input_init(g_ctx);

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

    /* Load and run the default app */
    js_app_boot();
}

/* Called from JS via setLoop() — runs each frame */
static JSValue g_loop_func = JS_UNDEFINED;

JSValue js_m5stack_millis(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv) {
    return JS_NewInt32(ctx, esp_timer_get_time() / 1000);
}

JSValue js_m5stack_set_loop(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv) {
    if (!JS_IsFunction(ctx, argv[0])) {
        return JS_ThrowTypeError(ctx, "expected a function");
    }
    JS_FreeValue(g_ctx, g_loop_func);
    g_loop_func = JS_DupValue(ctx, argv[0]);
    ESP_LOGI(TAG, "JS loop function registered");
    return JS_UNDEFINED;
}

JSValue js_m5stack_gc(JSContext *ctx, JSValueConst this_val,
                       int argc, JSValueConst *argv) {
    JS_RunGC(g_rt);
    return JS_UNDEFINED;
}

/* m5stack.runApp(name) — evaluate /storage/apps/<name>.js (or /storage/<name>).
 * The menu (main.js) uses this to launch apps; the app's setLoop() call is
 * intercepted by the menu's JS-level override, so the shell keeps control. */
static JSValue js_m5stack_run_app(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
    if (argc < 1) return JS_ThrowTypeError(ctx, "runApp(name)");
    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_EXCEPTION;

    char path[96];
    if (strstr(name, ".js")) snprintf(path, sizeof(path), "/storage/apps/%s", name);
    else                     snprintf(path, sizeof(path), "/storage/apps/%s.js", name);

    int rc = js_run_app(path);
    if (rc != 0) {
        /* Fallback: root of storage (e.g. uploaded "menu.js" without .js suffix handling) */
        if (strstr(name, ".js")) snprintf(path, sizeof(path), "/storage/%s", name);
        else                     snprintf(path, sizeof(path), "/storage/%s.js", name);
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
    return JS_UNDEFINED;
}

void app_loop(void) {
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

    /* Always delay to let display flush and avoid hogging the CPU, 
       even if no JS loop is registered */
    vTaskDelay(pdMS_TO_TICKS(16));  /* ~60 FPS target */
}

void app_main(void) {
    ESP_LOGI(TAG, "M5Stack QuickJS OS starting...");

    /* Initialize NVS (required for WiFi/Bluetooth if needed later) */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    /* Initialize LittleFS storage partition */
    js_storage_init();
    js_transfer_start();

    /* Initialize display hardware */
    js_display_hw_init();

    /* Initialize input (buttons) */
    js_input_hw_init();

    /* Boot QuickJS and load default app */
    init_quickjs();

    ESP_LOGI(TAG, "System ready — running JS apps");

    /* Main loop: process JS + call user's loop() */
    while (1) {
        app_loop();
    }
}
