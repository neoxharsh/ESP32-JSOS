/*
 * M5Stack QuickJS OS — freeze watchdog (see js_watchdog.h)
 *
 * Heartbeat is stamped by app_loop() every iteration (~16 ms). A low-priority
 * monitor task reboots the system when the loop has been silent for
 * WD_TIMEOUT_MS. Long legitimate blocking calls (net.get <= 60 s, SD ops,
 * OTA) stay well under the timeout; apps doing something even longer can
 * call watchdog.beat() from JS.
 */

#include <stdio.h>
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "js_watchdog.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-watchdog";

#define WD_TIMEOUT_MS   120000  /* loop silent this long -> reboot */
#define WD_CHECK_MS      5000   /* monitor wake period */

static volatile int64_t s_last_beat_us = 0;   /* 0 = no beat yet */
static volatile uint32_t s_beats = 0;

static void wd_task(void *arg)
{
    /* Grace: wait for the first beat (boot, storage self-heal, ...). */
    while (s_last_beat_us == 0) vTaskDelay(pdMS_TO_TICKS(500));

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(WD_CHECK_MS));
        int64_t now = esp_timer_get_time();
        int64_t silent_ms = (now - s_last_beat_us) / 1000;
        if (silent_ms > WD_TIMEOUT_MS) {
            ESP_LOGE(TAG, "JS loop stalled %lld s (limit %d s) — rebooting",
                     (long long)(silent_ms / 1000), WD_TIMEOUT_MS / 1000);
            vTaskDelay(pdMS_TO_TICKS(100));   /* let the log flush */
            esp_restart();
        }
    }
}

void js_watchdog_init(void)
{
    xTaskCreate(wd_task, "js-wdt", 3072, NULL, 3, NULL);
    ESP_LOGI(TAG, "freeze watchdog armed (timeout %d ms)", WD_TIMEOUT_MS);
}

void js_watchdog_beat(void)
{
    s_last_beat_us = esp_timer_get_time();
    s_beats++;
}

/* ------------------------------------------------------------------ */
/* JS API: watchdog.beat() / watchdog.status()                         */
/* ------------------------------------------------------------------ */

static JSValue js_wd_beat(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    js_watchdog_beat();
    return JS_TRUE;
}

static JSValue js_wd_status(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSValue o = JS_NewObject(ctx);
    int64_t silent = s_last_beat_us ? (esp_timer_get_time() - s_last_beat_us) / 1000 : -1;
    JS_SetPropertyStr(ctx, o, "beats", JS_NewInt32(ctx, (int32_t)s_beats));
    JS_SetPropertyStr(ctx, o, "silentMs", JS_NewInt64(ctx, silent));
    JS_SetPropertyStr(ctx, o, "timeoutMs", JS_NewInt32(ctx, WD_TIMEOUT_MS));
    return o;
}

void js_watchdog_init_js(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);
    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("beat",   0, js_wd_beat),
        JS_CFUNC_DEF("status", 0, js_wd_status),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));
    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "watchdog", obj);
}
