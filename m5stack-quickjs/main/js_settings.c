/*
 * M5Stack QuickJS OS — persistent settings (see js_settings.h)
 *
 * Stored as a flat JSON object in /storage/settings.json. Loads at boot,
 * saves debounced (>= 2 s after the last change) from the app loop tick.
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "cJSON.h"

#include "js_settings.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-settings";
#define SETTINGS_PATH "/storage/settings.json"
#define SAVE_DEBOUNCE_MS 2000

static cJSON *s_root = NULL;          /* owned */
static bool s_dirty = false;
static int64_t s_last_save_us = 0;
static char s_json_buf[1024];         /* serialized view for web/getters */

/* Defaults — applied for every key missing from the file. */
static const char *DEFAULTS_JSON =
    "{"
    "\"bootApp\":\"\","
    "\"autoNtp\":true,"
    "\"ntpServer\":\"pool.ntp.org\","
    "\"volume\":120,"
    "\"ledBrightness\":140,"
    "\"weatherName\":\"Vadodara\","
    "\"weatherLat\":22.3072,"
    "\"weatherLon\":73.1812"
    "}";

static void settings_reserialize(void)
{
    char *txt = cJSON_PrintUnformatted(s_root);
    if (txt) {
        snprintf(s_json_buf, sizeof(s_json_buf), "%s", txt);
        cJSON_free(txt);
    }
}

static void settings_save(void)
{
    if (!s_root) return;
    cJSON *txt_json = cJSON_PrintUnformatted(s_root);
    if (!txt_json) return;
    FILE *f = fopen(SETTINGS_PATH, "w");
    if (f) {
        fwrite(txt_json, 1, strlen(txt_json), f);
        fclose(f);
        s_last_save_us = esp_timer_get_time();
        s_dirty = false;
        ESP_LOGI(TAG, "saved %s (%d bytes)", SETTINGS_PATH, (int)strlen(txt_json));
    } else {
        ESP_LOGE(TAG, "save failed: %s", SETTINGS_PATH);
    }
    cJSON_free(txt_json);
}

void js_settings_init(void)
{
    /* Start from defaults, then overlay the file. */
    s_root = cJSON_Parse(DEFAULTS_JSON);
    FILE *f = fopen(SETTINGS_PATH, "r");
    if (f) {
        static char buf[2048];
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        buf[n] = 0;
        cJSON *file = cJSON_Parse(buf);
        if (file && cJSON_IsObject(file)) {
            const cJSON *it = NULL;
            cJSON_ArrayForEach(it, file) {
                /* Replace (or add) the key in the defaults tree. */
                cJSON *ex = cJSON_DetachItemViaPointer(s_root, it);
                if (ex) cJSON_Delete(ex);
                cJSON_AddItemToObject(s_root, it->string, cJSON_Duplicate(it, 1));
            }
        } else {
            ESP_LOGW(TAG, "settings.json unparseable — using defaults");
        }
        if (file) cJSON_Delete(file);
        ESP_LOGI(TAG, "settings loaded from %s", SETTINGS_PATH);
    } else {
        ESP_LOGI(TAG, "no settings.json yet — using defaults");
    }
    settings_reserialize();
    settings_save();   /* persist the effective set once at boot */
}

void js_settings_tick(void)
{
    if (!s_dirty) return;
    if (esp_timer_get_time() - s_last_save_us < SAVE_DEBOUNCE_MS * 1000) return;
    settings_save();
    settings_reserialize();
}

const char *js_settings_json(void)
{
    return s_json_buf;
}

bool js_settings_apply_json(const char *json)
{
    cJSON *obj = cJSON_Parse(json);
    if (!obj || !cJSON_IsObject(obj)) {
        if (obj) cJSON_Delete(obj);
        return false;
    }
    const cJSON *it = NULL;
    cJSON_ArrayForEach(it, obj) {
        cJSON *ex = cJSON_DetachItemViaPointer(s_root, it);
        if (ex) cJSON_Delete(ex);
        cJSON_AddItemToObject(s_root, it->string, cJSON_Duplicate(it, 1));
    }
    cJSON_Delete(obj);
    s_dirty = true;
    settings_reserialize();
    settings_save();
    return true;
}

static const cJSON *settings_find(const char *key)
{
    return s_root ? cJSON_GetObjectItemCaseSensitive(s_root, key) : NULL;
}

int js_settings_get_int(const char *key, int def)
{
    const cJSON *it = settings_find(key);
    if (!it) return def;
    if (cJSON_IsNumber(it)) return (int)it->valuedouble;
    if (cJSON_IsBool(it)) return cJSON_IsTrue(it) ? 1 : 0;
    return def;
}

bool js_settings_get_bool(const char *key, bool def)
{
    const cJSON *it = settings_find(key);
    if (!it) return def;
    if (cJSON_IsBool(it)) return cJSON_IsTrue(it);
    if (cJSON_IsNumber(it)) return it->valuedouble != 0;
    return def;
}

double js_settings_get_num(const char *key, double def)
{
    const cJSON *it = settings_find(key);
    return (it && cJSON_IsNumber(it)) ? it->valuedouble : def;
}

const char *js_settings_get_str(const char *key, const char *def)
{
    const cJSON *it = settings_find(key);
    return (it && cJSON_IsString(it) && it->valuestring) ? it->valuestring : def;
}

/* ------------------------------------------------------------------ */
/* JS API: settings.get(k) / set(k,v) / all() / save()                 */
/* ------------------------------------------------------------------ */

static void cJSON_to_js(JSContext *ctx, const cJSON *it, JSValue *out)
{
    if (cJSON_IsNull(it))    *out = JS_NULL;
    else if (cJSON_IsTrue(it))  *out = JS_TRUE;
    else if (cJSON_IsFalse(it)) *out = JS_FALSE;
    else if (cJSON_IsNumber(it)) *out = JS_NewFloat64(ctx, it->valuedouble);
    else if (cJSON_IsString(it)) *out = JS_NewString(ctx, it->valuestring ? it->valuestring : "");
    else if (cJSON_IsArray(it)) {
        JSValue arr = JS_NewArray(ctx);
        int i = 0;
        const cJSON *ch = NULL;
        cJSON_ArrayForEach(ch, it) {
            JSValue v;
            cJSON_to_js(ctx, ch, &v);
            JS_SetPropertyUint32(ctx, arr, (uint32_t)i++, v);
        }
        *out = arr;
    } else if (cJSON_IsObject(it)) {
        JSValue o = JS_NewObject(ctx);
        const cJSON *ch = NULL;
        cJSON_ArrayForEach(ch, it) {
            JSValue v;
            cJSON_to_js(ctx, ch, &v);
            JS_SetPropertyStr(ctx, o, ch->string ? ch->string : "", v);
        }
        *out = o;
    } else {
        *out = JS_NULL;
    }
}

static JSValue js_settings_get(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *key = JS_ToCString(ctx, argv[0]);
    if (!key) return JS_NULL;
    const cJSON *it = settings_find(key);
    JSValue out;
    if (it) cJSON_to_js(ctx, it, &out);
    else    out = JS_NULL;
    JS_FreeCString(ctx, key);
    return out;
}

static JSValue js_settings_set(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *key = JS_ToCString(ctx, argv[0]);
    if (!key) return JS_FALSE;
    /* Convert the JS value to cJSON. */
    cJSON *val = NULL;
    if (JS_IsNumber(argv[1])) {
        double d; JS_ToFloat64(ctx, &d, argv[1]);
        val = cJSON_CreateNumber(d);
    } else if (JS_IsString(argv[1])) {
        const char *s = JS_ToCString(ctx, argv[1]);
        val = cJSON_CreateString(s ? s : "");
        JS_FreeCString(ctx, s);
    } else if (JS_IsBool(argv[1])) {
        val = (JS_ToBool(ctx, argv[1]) == 1) ? cJSON_CreateTrue() : cJSON_CreateFalse();
    } else if (JS_IsNull(argv[1]) || JS_IsUndefined(argv[1])) {
        val = cJSON_CreateNull();
    } else {
        val = cJSON_CreateNull();   /* objects/arrays unsupported by design */
    }
    if (val) {
        cJSON *ex = cJSON_DetachItemViaPointer(s_root, key);
        if (ex) cJSON_Delete(ex);
        cJSON_AddItemToObject(s_root, key, val);
        s_dirty = true;
        settings_reserialize();
    }
    JS_FreeCString(ctx, key);
    return val ? JS_TRUE : JS_FALSE;
}

static JSValue js_settings_all(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSValue out;
    if (s_root) cJSON_to_js(ctx, s_root, &out);
    else        out = JS_NewObject(ctx);
    return out;
}

static JSValue js_settings_save(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    settings_save();
    return JS_TRUE;
}

void js_settings_init_js(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);
    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("get",  1, js_settings_get),
        JS_CFUNC_DEF("set",  2, js_settings_set),
        JS_CFUNC_DEF("all",  0, js_settings_all),
        JS_CFUNC_DEF("save", 0, js_settings_save),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));
    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "settings", obj);
}
