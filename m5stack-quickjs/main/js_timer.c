#include "js_timer.h"

#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "js-timer";

#define JS_MAX_TIMERS 32

typedef struct {
    int32_t id;
    bool active;
    bool repeat;
    int64_t interval_us;
    int64_t next_fire_us;
    JSValue fn;
    int argc;
    JSValue *argv;
} js_timer_slot_t;

static js_timer_slot_t s_timers[JS_MAX_TIMERS];
static int32_t s_next_id = 1;

static void free_slot(JSContext *ctx, js_timer_slot_t *t)
{
    if (!t->active) return;
    t->active = false;
    JS_FreeValue(ctx, t->fn);
    t->fn = JS_UNDEFINED;
    if (t->argv) {
        for (int i = 0; i < t->argc; i++) {
            JS_FreeValue(ctx, t->argv[i]);
        }
        free(t->argv);
        t->argv = NULL;
    }
    t->argc = 0;
}

bool js_timer_clear(JSContext *ctx, int32_t id)
{
    if (id <= 0) return false;
    for (int i = 0; i < JS_MAX_TIMERS; i++) {
        if (s_timers[i].active && s_timers[i].id == id) {
            free_slot(ctx, &s_timers[i]);
            return true;
        }
    }
    return false;
}

int js_timer_active_count(void)
{
    int n = 0;
    for (int i = 0; i < JS_MAX_TIMERS; i++) {
        if (s_timers[i].active) n++;
    }
    return n;
}

static JSValue create_timer(JSContext *ctx, int argc, JSValueConst *argv, bool repeat)
{
    if (argc < 1 || !JS_IsFunction(ctx, argv[0])) {
        return JS_ThrowTypeError(ctx, repeat ? "setInterval(fn, ms?, ...args)"
                                             : "setTimeout(fn, ms?, ...args)");
    }

    int32_t ms = 0;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) {
        if (JS_ToInt32(ctx, &ms, argv[1])) return JS_EXCEPTION;
    }
    if (ms < 0) ms = 0;
    if (repeat && ms < 1) ms = 1;

    int slot = -1;
    for (int i = 0; i < JS_MAX_TIMERS; i++) {
        if (!s_timers[i].active) { slot = i; break; }
    }
    if (slot < 0) {
        return JS_ThrowRangeError(ctx, "timer queue full (%d max)", JS_MAX_TIMERS);
    }

    int extra = argc > 2 ? (argc - 2) : 0;
    JSValue *args_copy = NULL;
    if (extra > 0) {
        args_copy = malloc(sizeof(JSValue) * (size_t)extra);
        if (!args_copy) return JS_ThrowOutOfMemory(ctx);
        for (int i = 0; i < extra; i++) {
            args_copy[i] = JS_DupValue(ctx, argv[2 + i]);
        }
    }

    int32_t id = s_next_id++;
    if (s_next_id <= 0) s_next_id = 1;

    js_timer_slot_t *t = &s_timers[slot];
    t->id = id;
    t->active = true;
    t->repeat = repeat;
    t->interval_us = (int64_t)ms * 1000LL;
    t->next_fire_us = esp_timer_get_time() + t->interval_us;
    t->fn = JS_DupValue(ctx, argv[0]);
    t->argc = extra;
    t->argv = args_copy;

    return JS_NewInt32(ctx, id);
}

static JSValue js_set_timeout(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return create_timer(ctx, argc, argv, false);
}

static JSValue js_set_interval(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return create_timer(ctx, argc, argv, true);
}

static JSValue js_clear_timer(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1 || JS_IsNull(argv[0]) || JS_IsUndefined(argv[0])) {
        return JS_UNDEFINED;
    }
    int32_t id = 0;
    if (JS_ToInt32(ctx, &id, argv[0]) == 0) {
        js_timer_clear(ctx, id);
    }
    return JS_UNDEFINED;
}

void js_timer_poll(JSContext *ctx)
{
    int64_t now = esp_timer_get_time();

    for (int i = 0; i < JS_MAX_TIMERS; i++) {
        js_timer_slot_t *t = &s_timers[i];
        if (!t->active || now < t->next_fire_us) continue;

        int32_t cur_id = t->id;
        bool is_repeat = t->repeat;
        JSValue fn = JS_DupValue(ctx, t->fn);
        int argc = t->argc;
        JSValue *argv = NULL;
        if (argc > 0 && t->argv) {
            argv = malloc(sizeof(JSValue) * (size_t)argc);
            if (argv) {
                for (int j = 0; j < argc; j++) {
                    argv[j] = JS_DupValue(ctx, t->argv[j]);
                }
            } else {
                argc = 0;
            }
        }

        if (!is_repeat) {
            free_slot(ctx, t);
        } else {
            /* Advance without spiral-of-death if a slow frame fell behind */
            t->next_fire_us += t->interval_us;
            if (t->next_fire_us < now) {
                t->next_fire_us = now + t->interval_us;
            }
        }

        JSValue ret = JS_Call(ctx, fn, JS_UNDEFINED, argc, argv);
        if (JS_IsException(ret)) {
            JSValue e = JS_GetException(ctx);
            const char *s = JS_ToCString(ctx, e);
            ESP_LOGE(TAG, "timer %ld threw: %s", (long)cur_id, s ? s : "error");
            if (s) JS_FreeCString(ctx, s);
            JS_FreeValue(ctx, e);
        }
        JS_FreeValue(ctx, ret);
        JS_FreeValue(ctx, fn);
        if (argv) {
            for (int j = 0; j < argc; j++) JS_FreeValue(ctx, argv[j]);
            free(argv);
        }
    }
}

void js_timer_init(JSContext *ctx)
{
    memset(s_timers, 0, sizeof(s_timers));
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "setTimeout",
                      JS_NewCFunction(ctx, js_set_timeout, "setTimeout", 2));
    JS_SetPropertyStr(ctx, global, "setInterval",
                      JS_NewCFunction(ctx, js_set_interval, "setInterval", 2));
    JS_SetPropertyStr(ctx, global, "clearTimeout",
                      JS_NewCFunction(ctx, js_clear_timer, "clearTimeout", 1));
    JS_SetPropertyStr(ctx, global, "clearInterval",
                      JS_NewCFunction(ctx, js_clear_timer, "clearInterval", 1));
    JS_FreeValue(ctx, global);
    ESP_LOGI(TAG, "Timers registered (setTimeout/setInterval, max=%d)", JS_MAX_TIMERS);
}
