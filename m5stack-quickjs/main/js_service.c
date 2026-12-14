#include "js_service.h"
#include "js_app_loader.h"
#include "js_settings.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "js-svc";

#define JS_MAX_SERVICES 16
#define SERVICES_DIR    "/storage/services"

typedef struct {
    bool active;
    bool running;
    char name[32];
    int64_t interval_us;
    int64_t next_fire_us;
    uint32_t runs;
    int64_t last_ms;
    char last_err[96];
    JSValue fn;
} js_svc_entry_t;

static js_svc_entry_t s_svcs[JS_MAX_SERVICES];
static SemaphoreHandle_t s_lock = NULL;
static JSContext *s_ctx = NULL;

static void svc_lock(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void svc_unlock(void)
{
    if (s_lock) xSemaphoreGive(s_lock);
}

static void settings_key_for(const char *name, char *out, size_t sz)
{
    snprintf(out, sz, "svc_%s", name);
}

bool js_service_is_enabled(const char *name)
{
    if (!name || !name[0]) return false;
    char key[40];
    settings_key_for(name, key, sizeof(key));
    return js_settings_get_bool(key, true);
}

bool js_service_set_enabled(const char *name, bool enabled)
{
    if (!name || !name[0]) return false;
    char json[96];
    snprintf(json, sizeof(json), "{\"svc_%s\":%s}", name, enabled ? "true" : "false");
    return js_settings_apply_json(json);
}

static int find_svc_locked(const char *name)
{
    for (int i = 0; i < JS_MAX_SERVICES; i++) {
        if (s_svcs[i].active && strcmp(s_svcs[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static bool has_js_suffix(const char *n)
{
    size_t l = strlen(n);
    return l > 3 && strcasecmp(n + l - 3, ".js") == 0;
}

static void strip_js_suffix(const char *filename, char *out, size_t sz)
{
    snprintf(out, sz, "%s", filename);
    size_t l = strlen(out);
    if (l > 3 && strcasecmp(out + l - 3, ".js") == 0) {
        out[l - 3] = '\0';
    }
}

bool js_service_start_by_name(const char *name)
{
    if (!name || !name[0]) return false;

    svc_lock();
    int idx = find_svc_locked(name);
    if (idx >= 0) {
        s_svcs[idx].running = true;
        s_svcs[idx].next_fire_us = esp_timer_get_time();
        s_svcs[idx].last_err[0] = '\0';
        svc_unlock();
        return true;
    }
    svc_unlock();

    /* Not registered yet: try loading /storage/services/<name>.js */
    char path[128];
    snprintf(path, sizeof(path), "%s/%s%s", SERVICES_DIR, name, has_js_suffix(name) ? "" : ".js");
    return js_run_app(path) == 0;
}

bool js_service_stop_by_name(const char *name)
{
    if (!name || !name[0]) return false;
    svc_lock();
    int idx = find_svc_locked(name);
    if (idx >= 0) {
        s_svcs[idx].running = false;
        svc_unlock();
        return true;
    }
    svc_unlock();
    return false;
}

int js_service_count(void)
{
    int c = 0;
    svc_lock();
    for (int i = 0; i < JS_MAX_SERVICES; i++) {
        if (s_svcs[i].active) c++;
    }
    svc_unlock();
    return c;
}

/* ---------------- JS Bindings ---------------- */

static JSValue js_svc_register(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsFunction(ctx, argv[1])) {
        return JS_ThrowTypeError(ctx, "service.register(name, fn, intervalMs?)");
    }

    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_EXCEPTION;

    int32_t ms = 1000;
    if (argc >= 3 && !JS_IsUndefined(argv[2])) {
        if (JS_ToInt32(ctx, &ms, argv[2])) {
            JS_FreeCString(ctx, name);
            return JS_EXCEPTION;
        }
    }
    if (ms < 0) ms = 0;

    svc_lock();
    int idx = find_svc_locked(name);
    if (idx < 0) {
        for (int i = 0; i < JS_MAX_SERVICES; i++) {
            if (!s_svcs[i].active) { idx = i; break; }
        }
    }
    if (idx < 0) {
        svc_unlock();
        JS_FreeCString(ctx, name);
        return JS_ThrowRangeError(ctx, "service registry full (%d max)", JS_MAX_SERVICES);
    }

    JSValue old_fn = s_svcs[idx].active ? s_svcs[idx].fn : JS_UNDEFINED;
    s_svcs[idx].active = true;
    s_svcs[idx].running = true;
    snprintf(s_svcs[idx].name, sizeof(s_svcs[idx].name), "%s", name);
    s_svcs[idx].interval_us = (int64_t)ms * 1000LL;
    s_svcs[idx].next_fire_us = esp_timer_get_time() + s_svcs[idx].interval_us;
    s_svcs[idx].last_err[0] = '\0';
    s_svcs[idx].fn = JS_DupValue(ctx, argv[1]);
    svc_unlock();

    if (!JS_IsUndefined(old_fn)) {
        JS_FreeValue(ctx, old_fn);
    }
    ESP_LOGI(TAG, "registered service '%s' (interval=%ld ms)", name, (long)ms);
    JS_FreeCString(ctx, name);
    return JS_TRUE;
}

static JSValue js_svc_unregister(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_ThrowTypeError(ctx, "service.unregister(name)");
    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_EXCEPTION;

    JSValue old_fn = JS_UNDEFINED;
    bool found = false;
    svc_lock();
    int idx = find_svc_locked(name);
    if (idx >= 0) {
        old_fn = s_svcs[idx].fn;
        memset(&s_svcs[idx], 0, sizeof(s_svcs[idx]));
        s_svcs[idx].fn = JS_UNDEFINED;
        found = true;
    }
    svc_unlock();

    if (!JS_IsUndefined(old_fn)) JS_FreeValue(ctx, old_fn);
    JS_FreeCString(ctx, name);
    return JS_NewBool(ctx, found);
}

static JSValue js_svc_start(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_ThrowTypeError(ctx, "service.start(name)");
    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_EXCEPTION;
    bool ok = js_service_start_by_name(name);
    JS_FreeCString(ctx, name);
    return JS_NewBool(ctx, ok);
}

static JSValue js_svc_stop(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_ThrowTypeError(ctx, "service.stop(name)");
    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_EXCEPTION;
    bool ok = js_service_stop_by_name(name);
    JS_FreeCString(ctx, name);
    return JS_NewBool(ctx, ok);
}

static JSValue js_svc_enable(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 2) return JS_ThrowTypeError(ctx, "service.enable(name, enabled)");
    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_EXCEPTION;
    bool en = JS_ToBool(ctx, argv[1]) > 0;
    bool ok = js_service_set_enabled(name, en);
    JS_FreeCString(ctx, name);
    return JS_NewBool(ctx, ok);
}

static JSValue js_svc_is_enabled(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_ThrowTypeError(ctx, "service.isEnabled(name)");
    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_EXCEPTION;
    bool en = js_service_is_enabled(name);
    JS_FreeCString(ctx, name);
    return JS_NewBool(ctx, en);
}

/* Collect merged view of registered + /storage/services/ .js entries */
typedef struct {
    char name[32];
    bool registered;
    bool running;
    bool enabled;
    bool has_file;
    int32_t interval_ms;
    uint32_t runs;
    int64_t last_ms;
    char last_err[96];
} svc_view_t;

static int collect_service_views(svc_view_t *out, int max_out)
{
    int n = 0;

    svc_lock();
    for (int i = 0; i < JS_MAX_SERVICES && n < max_out; i++) {
        if (!s_svcs[i].active) continue;
        svc_view_t *v = &out[n++];
        memset(v, 0, sizeof(*v));
        snprintf(v->name, sizeof(v->name), "%s", s_svcs[i].name);
        v->registered = true;
        v->running = s_svcs[i].running;
        v->enabled = js_service_is_enabled(v->name);
        v->interval_ms = (int32_t)(s_svcs[i].interval_us / 1000LL);
        v->runs = s_svcs[i].runs;
        v->last_ms = s_svcs[i].last_ms;
        snprintf(v->last_err, sizeof(v->last_err), "%s", s_svcs[i].last_err);
    }
    svc_unlock();

    DIR *d = opendir(SERVICES_DIR);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.' || !has_js_suffix(de->d_name)) continue;
            char stem[32];
            strip_js_suffix(de->d_name, stem, sizeof(stem));
            int found = -1;
            for (int i = 0; i < n; i++) {
                if (strcmp(out[i].name, stem) == 0) { found = i; break; }
            }
            if (found >= 0) {
                out[found].has_file = true;
            } else if (n < max_out) {
                svc_view_t *v = &out[n++];
                memset(v, 0, sizeof(*v));
                snprintf(v->name, sizeof(v->name), "%s", stem);
                v->has_file = true;
                v->enabled = js_service_is_enabled(stem);
            }
        }
        closedir(d);
    }

    return n;
}

static JSValue js_svc_list(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    svc_view_t views[JS_MAX_SERVICES * 2];
    int n = collect_service_views(views, JS_MAX_SERVICES * 2);

    JSValue arr = JS_NewArray(ctx);
    for (int i = 0; i < n; i++) {
        JSValue o = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, o, "name", JS_NewString(ctx, views[i].name));
        JS_SetPropertyStr(ctx, o, "registered", JS_NewBool(ctx, views[i].registered));
        JS_SetPropertyStr(ctx, o, "running", JS_NewBool(ctx, views[i].running));
        JS_SetPropertyStr(ctx, o, "enabled", JS_NewBool(ctx, views[i].enabled));
        JS_SetPropertyStr(ctx, o, "hasFile", JS_NewBool(ctx, views[i].has_file));
        JS_SetPropertyStr(ctx, o, "intervalMs", JS_NewInt32(ctx, views[i].interval_ms));
        JS_SetPropertyStr(ctx, o, "runs", JS_NewInt32(ctx, (int32_t)views[i].runs));
        JS_SetPropertyStr(ctx, o, "lastMs", JS_NewInt32(ctx, (int32_t)views[i].last_ms));
        JS_SetPropertyStr(ctx, o, "lastErr", JS_NewString(ctx, views[i].last_err));
        JS_SetPropertyUint32(ctx, arr, (uint32_t)i, o);
    }
    return arr;
}

static void json_escape(const char *in, char *out, size_t sz)
{
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 2 < sz; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '"' || c == '\\') {
            out[o++] = '\\';
            out[o++] = (char)c;
        } else if (c >= 0x20) {
            out[o++] = (char)c;
        }
    }
    out[o] = '\0';
}

void js_service_list_json(char *buf, size_t sz)
{
    if (!buf || sz < 4) return;
    svc_view_t views[JS_MAX_SERVICES * 2];
    int n = collect_service_views(views, JS_MAX_SERVICES * 2);

    size_t pos = (size_t)snprintf(buf, sz, "{\"services\":[");
    for (int i = 0; i < n && pos + 16 < sz; i++) {
        char ename[72], eerr[200];
        json_escape(views[i].name, ename, sizeof(ename));
        json_escape(views[i].last_err, eerr, sizeof(eerr));
        int added = snprintf(buf + pos, sz - pos,
            "%s{\"name\":\"%s\",\"registered\":%s,\"running\":%s,\"enabled\":%s,"
            "\"hasFile\":%s,\"intervalMs\":%ld,\"runs\":%lu,\"lastMs\":%lld,\"lastErr\":\"%s\"}",
            i > 0 ? "," : "",
            ename,
            views[i].registered ? "true" : "false",
            views[i].running ? "true" : "false",
            views[i].enabled ? "true" : "false",
            views[i].has_file ? "true" : "false",
            (long)views[i].interval_ms,
            (unsigned long)views[i].runs,
            (long long)views[i].last_ms,
            eerr);
        if (added > 0 && (size_t)added < sz - pos) pos += (size_t)added;
        else break;
    }
    snprintf(buf + pos, sz - pos, "]}");
}

static int boot_services_dir(const char *dir)
{
    int started = 0;
    DIR *d = opendir(dir);
    if (!d) return 0;

    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.' || !has_js_suffix(de->d_name)) continue;
        char stem[32];
        strip_js_suffix(de->d_name, stem, sizeof(stem));
        if (!js_service_is_enabled(stem)) {
            ESP_LOGI(TAG, "service '%s' disabled — skipping auto-start", stem);
            continue;
        }
        char path[300];
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        if (js_run_app(path) == 0) {
            started++;
        }
    }
    closedir(d);
    return started;
}

void js_service_boot(void)
{
    mkdir(SERVICES_DIR, 0755);
    int n = boot_services_dir(SERVICES_DIR);
    n += boot_services_dir("/sd/services");
    ESP_LOGI(TAG, "Auto-started %d background service(s)", n);
}

static JSValue js_svc_boot(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    mkdir(SERVICES_DIR, 0755);
    int n = boot_services_dir(SERVICES_DIR);
    return JS_NewInt32(ctx, n);
}

void js_service_poll(JSContext *ctx)
{
    if (!ctx) return;
    int64_t now = esp_timer_get_time();

    for (int i = 0; i < JS_MAX_SERVICES; i++) {
        JSValue fn = JS_UNDEFINED;
        svc_lock();
        if (s_svcs[i].active && s_svcs[i].running && now >= s_svcs[i].next_fire_us) {
            fn = JS_DupValue(ctx, s_svcs[i].fn);
            s_svcs[i].next_fire_us += s_svcs[i].interval_us;
            if (s_svcs[i].next_fire_us < now) {
                s_svcs[i].next_fire_us = now + s_svcs[i].interval_us;
            }
        }
        svc_unlock();

        if (JS_IsUndefined(fn)) continue;

        JSValue ret = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
        char errbuf[96] = {0};
        if (JS_IsException(ret)) {
            JSValue e = JS_GetException(ctx);
            const char *s = JS_ToCString(ctx, e);
            if (s) {
                snprintf(errbuf, sizeof(errbuf), "%s", s);
                JS_FreeCString(ctx, s);
            } else {
                snprintf(errbuf, sizeof(errbuf), "exception");
            }
            JS_FreeValue(ctx, e);
        }
        JS_FreeValue(ctx, ret);
        JS_FreeValue(ctx, fn);

        svc_lock();
        if (s_svcs[i].active) {
            s_svcs[i].runs++;
            s_svcs[i].last_ms = esp_timer_get_time() / 1000LL;
            snprintf(s_svcs[i].last_err, sizeof(s_svcs[i].last_err), "%s", errbuf);
            if (errbuf[0]) {
                ESP_LOGE(TAG, "service '%s' error: %s", s_svcs[i].name, errbuf);
            }
        }
        svc_unlock();
    }
}

void js_service_init(JSContext *ctx)
{
    s_ctx = ctx;
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    for (int i = 0; i < JS_MAX_SERVICES; i++) {
        memset(&s_svcs[i], 0, sizeof(s_svcs[i]));
        s_svcs[i].fn = JS_UNDEFINED;
    }

    JSValue obj = JS_NewObject(ctx);
    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("register",   3, js_svc_register),
        JS_CFUNC_DEF("unregister", 1, js_svc_unregister),
        JS_CFUNC_DEF("remove",     1, js_svc_unregister),
        JS_CFUNC_DEF("start",      1, js_svc_start),
        JS_CFUNC_DEF("stop",       1, js_svc_stop),
        JS_CFUNC_DEF("enable",     2, js_svc_enable),
        JS_CFUNC_DEF("isEnabled",  1, js_svc_is_enabled),
        JS_CFUNC_DEF("list",       0, js_svc_list),
        JS_CFUNC_DEF("boot",       0, js_svc_boot),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, sizeof(funcs) / sizeof(funcs[0]));

    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "service", obj);
    JS_FreeValue(ctx, global);

    ESP_LOGI(TAG, "Background service registry initialized (max=%d)", JS_MAX_SERVICES);
}
