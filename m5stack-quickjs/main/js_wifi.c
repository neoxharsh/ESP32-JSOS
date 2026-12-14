/*
 * M5Stack QuickJS OS — Wi-Fi station + transfer AP (js_wifi)
 *
 * Owns the whole Wi-Fi stack:
 *   - js_wifi_transfer_start(): AP ("M5Stack-QuickJS") + STA bring-up
 *     (APSTA mode) and event handlers. Called by js_transfer_start().
 *   - js_wifi_boot_connect(): auto-connects the STA from /storage/wifi.json
 *     ({"ssid":..., "pass":..., "tz":...}) on every boot (async task).
 *   - Scan/connect are asynchronous: events arrive on the Wi-Fi/event task
 *     and are collected here; JS polls wifi.status()/scanResults() from the
 *     app loop.
 *
 * JS API:
 *   wifi.startScan() / scanBusy() / scanResults()  -> [{ssid,rssi,auth,channel,bssid}]|null
 *   wifi.connect(ssid, pass?) / disconnect()
 *   wifi.status()  -> {state, ssid, ip, rssi, channel}
 *   wifi.ip()
 *   wifi.saveConfig(ssid, pass?, tz?)  -> bool   (writes /storage/wifi.json)
 *   wifi.loadConfig()                  -> {ssid,tz,hasPass}|null
 */

#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "cJSON.h"

#include "js_wifi.h"
#include "js_time.h"
#include "js_mdns.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-wifi";

#define WIFI_MAX_AP   20
#define WIFI_CFG_PATH "/storage/wifi.json"
#define WIFI_NVS_NS   "wifi_cfg"

typedef enum {
    STA_IDLE = 0,
    STA_CONNECTING,
    STA_CONNECTED,
    STA_FAILED,
} sta_state_t;

static sta_state_t s_state = STA_IDLE;
static char s_ssid[33] = {0};
static char s_ip[16] = {0};
static int s_rssi = 0;

static bool s_scanning = false;
static int s_ap_num = 0;
static wifi_ap_record_t s_aps[WIFI_MAX_AP];
static SemaphoreHandle_t s_lock = NULL;
static SemaphoreHandle_t s_cfg_lock = NULL;

/* ------------------------------------------------------------------ */
/* Event handling                                                      */
/* ------------------------------------------------------------------ */

static void wifi_event_handler(void *arg, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    if (base == WIFI_EVENT) {
        switch (event_id) {
        case WIFI_EVENT_STA_START:
            s_state = STA_IDLE;
            break;
        case WIFI_EVENT_STA_CONNECTED:
            s_state = STA_CONNECTING;
            break;
        case WIFI_EVENT_STA_DISCONNECTED: {
            wifi_event_sta_disconnected_t *d = event_data;
            ESP_LOGI(TAG, "STA disconnected (reason %d)", d ? d->reason : -1);
            s_state = (s_state == STA_CONNECTING) ? STA_FAILED : STA_IDLE;
            s_ip[0] = 0;
            s_rssi = 0;
            js_mdns_update_ip("");   /* stop answering mDNS while offline */
            break;
        }
        case WIFI_EVENT_SCAN_DONE: {
            wifi_event_sta_scan_done_t *d = event_data;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_scanning = false;
            s_ap_num = 0;
            if (d && d->number > 0) {
                uint16_t n = d->number > WIFI_MAX_AP ? WIFI_MAX_AP : d->number;
                if (esp_wifi_scan_get_ap_records(&n, s_aps) == ESP_OK) {
                    s_ap_num = (int)n;
                } else {
                    esp_wifi_scan_get_ap_records(&s_ap_num, s_aps); /* drain */
                    s_ap_num = 0;
                }
            } else {
                esp_wifi_scan_get_ap_records(&s_ap_num, s_aps); /* drain */
                s_ap_num = 0;
            }
            xSemaphoreGive(s_lock);
            ESP_LOGI(TAG, "scan done: %d AP(s)", s_ap_num);
            break;
        }
        default:
            break;
        }
    } else if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = event_data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
        s_state = STA_CONNECTED;
        ESP_LOGI(TAG, "STA connected, ip %s", s_ip);
        js_mdns_update_ip(s_ip);   /* m5fire.local -> this IP (+ gratuitous announce) */
        js_time_auto_sync();       /* NTP sync in a one-shot task (settings-gated) */
    }
}

/* ------------------------------------------------------------------ */
/* Stack bring-up (AP + STA) — called from js_transfer_start()         */
/* ------------------------------------------------------------------ */

void js_wifi_transfer_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_cfg_lock = xSemaphoreCreateMutex();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_ap();
    /* STA interface for the JS `wifi` module. AP+STA concurrency: the
     * transfer AP keeps running while STA scans/connects (scanning briefly
     * hops the AP off-channel). */
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    wifi_config_t ap = { 0 };
    strcpy((char *)ap.ap.ssid, "M5Stack-QuickJS");
    strcpy((char *)ap.ap.password, "quickjs123");
    ap.ap.ssid_len = strlen((const char *)ap.ap.ssid);
    ap.ap.channel = 1;
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    ESP_ERROR_CHECK(esp_wifi_start());
    /* Disable modem sleep: in APSTA mode, power-save sleeping stalls AP
     * clients and large HTTP responses until httpd times out (EAGAIN). */
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    ESP_LOGI(TAG, "AP up: M5Stack-QuickJS / quickjs123 (APSTA mode)");
}

/* ------------------------------------------------------------------ */
/* wifi.json + NVS config (survives storage.bin re-flashes)            */
/* ------------------------------------------------------------------ */

static bool wifi_nvs_save(const char *ssid, const char *pass, int tz)
{
    nvs_handle_t h;
    if (nvs_open(WIFI_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_str(h, "ssid", ssid);
    if (err == ESP_OK) {
        if (pass && *pass) err = nvs_set_str(h, "pass", pass);
        else               nvs_erase_key(h, "pass");
    }
    if (err == ESP_OK) err = nvs_set_i32(h, "tz", (int32_t)tz);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}

static bool wifi_nvs_load(char *ssid, size_t sn, char *pass, size_t pn, int *tz)
{
    if (!ssid || !sn) return false;
    nvs_handle_t h;
    if (nvs_open(WIFI_NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = sn;
    esp_err_t err = nvs_get_str(h, "ssid", ssid, &len);
    if (err != ESP_OK || !ssid[0]) {
        ssid[0] = 0;
        nvs_close(h);
        return false;
    }
    if (pass && pn) {
        size_t plen = pn;
        if (nvs_get_str(h, "pass", pass, &plen) != ESP_OK) pass[0] = 0;
    }
    if (tz) {
        int32_t v = 0;
        if (nvs_get_i32(h, "tz", &v) == ESP_OK) *tz = (int)v;
    }
    nvs_close(h);
    return true;
}

static bool wifi_nvs_erase(void)
{
    nvs_handle_t h;
    if (nvs_open(WIFI_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    nvs_erase_all(h);
    esp_err_t err = nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}

static bool wifi_file_load(char *ssid, size_t sn, char *pass, size_t pn, int *tz)
{
    FILE *f = fopen(WIFI_CFG_PATH, "rb");
    if (!f) return false;
    static char buf[512];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;

    cJSON *j = cJSON_Parse(buf);
    if (!j) return false;
    const cJSON *jssid = cJSON_GetObjectItemCaseSensitive(j, "ssid");
    const cJSON *jpass = cJSON_GetObjectItemCaseSensitive(j, "pass");
    const cJSON *jtz   = cJSON_GetObjectItemCaseSensitive(j, "tz");
    if (cJSON_IsString(jssid) && ssid && sn)
        snprintf(ssid, sn, "%s", jssid->valuestring);
    if (cJSON_IsString(jpass) && pass && pn)
        snprintf(pass, pn, "%s", jpass->valuestring);
    if (cJSON_IsNumber(jtz) && tz)
        *tz = jtz->valueint;
    cJSON_Delete(j);
    return (ssid && ssid[0] != 0);
}

bool js_wifi_load_config(char *ssid, size_t sn, char *pass, size_t pn, int *tz)
{
    if (ssid && sn) ssid[0] = 0;
    if (pass && pn) pass[0] = 0;
    if (tz) *tz = 0;

    if (wifi_file_load(ssid, sn, pass, pn, tz)) return true;
    return wifi_nvs_load(ssid, sn, pass, pn, tz);
}

bool js_wifi_save_config(const char *ssid, const char *pass, int tz)
{
    if (!ssid || !*ssid) return false;
    xSemaphoreTake(s_cfg_lock, portMAX_DELAY);
    bool nvs_ok = wifi_nvs_save(ssid, pass, tz);
    bool file_ok = false;
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "ssid", ssid);
    if (pass && *pass) cJSON_AddStringToObject(j, "pass", pass);
    cJSON_AddNumberToObject(j, "tz", tz);
    char *s = cJSON_PrintUnformatted(j);
    if (s) {
        FILE *f = fopen(WIFI_CFG_PATH, "wb");
        if (f) {
            file_ok = (fwrite(s, 1, strlen(s), f) == strlen(s));
            fclose(f);
        }
        cJSON_free(s);
    }
    cJSON_Delete(j);
    xSemaphoreGive(s_cfg_lock);
    return file_ok || nvs_ok;
}

bool js_wifi_forget_config(void)
{
    xSemaphoreTake(s_cfg_lock, portMAX_DELAY);
    int urc = unlink(WIFI_CFG_PATH);
    bool nvs_ok = wifi_nvs_erase();
    xSemaphoreGive(s_cfg_lock);
    return (urc == 0) || nvs_ok;
}

/* ------------------------------------------------------------------ */
/* C-level connect (shared by JS API, web UI, boot auto-connect)       */
/* ------------------------------------------------------------------ */

bool js_wifi_connect_now(const char *ssid, const char *pass)
{
    if (!ssid || !*ssid) return false;
    wifi_config_t wc = {0};
    size_t sl = strlen(ssid);
    if (sl > 32) sl = 32;
    memcpy(wc.sta.ssid, ssid, sl);
    if (pass) {
        size_t pl = strlen(pass);
        if (pl > 64) pl = 64;
        memcpy(wc.sta.password, pass, pl);
    }
    s_state = STA_CONNECTING;
    strncpy(s_ssid, (const char *)wc.sta.ssid, sizeof(s_ssid) - 1);

    if (esp_wifi_set_config(WIFI_IF_STA, &wc) != ESP_OK ||
        esp_wifi_connect() != ESP_OK) {
        s_state = STA_FAILED;
        return false;
    }
    ESP_LOGI(TAG, "connecting to '%s'", s_ssid);
    return true;
}

/* Boot auto-connect: async task (waits for the stack to settle). */
static void wifi_boot_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(800));
    char ssid[33] = {0}, pass[65] = {0};
    int tz = 0;
    bool from_file = wifi_file_load(ssid, sizeof(ssid), pass, sizeof(pass), &tz);
    if (!from_file && !wifi_nvs_load(ssid, sizeof(ssid), pass, sizeof(pass), &tz)) {
        ESP_LOGI(TAG, "no %s or NVS config — skipping boot connect", WIFI_CFG_PATH);
        vTaskDelete(NULL);
        return;
    }
    if (from_file) {
        /* Mirror serial-PUT or user-edited wifi.json into NVS so it survives
         * future storage.bin flashes. */
        wifi_nvs_save(ssid, pass, tz);
    }
    if (tz) js_time_set_tz_minutes(tz);
    ESP_LOGI(TAG, "boot connect: '%s' (tz %+d)", ssid, tz);
    js_wifi_connect_now(ssid, pass[0] ? pass : NULL);
    vTaskDelete(NULL);
}

void js_wifi_boot_connect(void)
{
    xTaskCreate(wifi_boot_task, "wifi-boot", 4096, NULL, 4, NULL);
}

/* State getters for the web status endpoint. */
void js_wifi_sta_info(const char **state, char *ip, size_t ipsz, int *rssi)
{
    static const char *names[] = { "idle", "connecting", "connected", "failed" };
    *state = names[s_state];
    if (ip && ipsz) snprintf(ip, ipsz, "%s", s_ip);
    if (rssi) {
        *rssi = 0;
        if (s_state == STA_CONNECTED) {
            wifi_ap_record_t info;
            if (esp_wifi_sta_get_ap_info(&info) == ESP_OK) *rssi = info.rssi;
        }
    }
}

const char *js_wifi_get_ip(void)
{
    return s_ip;
}

/* ------------------------------------------------------------------ */
/* JS bindings                                                         */
/* ------------------------------------------------------------------ */

static JSValue js_wifi_start_scan(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_scanning = true;
    s_ap_num = 0;
    xSemaphoreGive(s_lock);

    wifi_scan_config_t cfg = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,               /* all channels */
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time = {
            .active = { .min = 120, .max = 240 },   /* ms per channel */
            .passive = 0,
        },
    };
    if (esp_wifi_scan_start(&cfg, false) != ESP_OK) {
        s_scanning = false;
        return JS_ThrowTypeError(ctx, "scan start failed (AP busy?)");
    }
    return JS_TRUE;
}

static JSValue js_wifi_scan_busy(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewBool(ctx, s_scanning);
}

static JSValue js_wifi_scan_results(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_ap_num;
    wifi_ap_record_t tmp[WIFI_MAX_AP];
    memcpy(tmp, s_aps, sizeof(wifi_ap_record_t) * (n > 0 ? n : 1));
    xSemaphoreGive(s_lock);

    if (n <= 0) return JS_NULL;

    JSValue arr = JS_NewArray(ctx);
    for (int i = 0; i < n; i++) {
        JSValue o = JS_NewObject(ctx);
        char bssid[18];
        snprintf(bssid, sizeof(bssid), "%02x:%02x:%02x:%02x:%02x:%02x",
                 tmp[i].bssid[0], tmp[i].bssid[1], tmp[i].bssid[2],
                 tmp[i].bssid[3], tmp[i].bssid[4], tmp[i].bssid[5]);
        JS_SetPropertyStr(ctx, o, "ssid", JS_NewString(ctx, (const char *)tmp[i].ssid));
        JS_SetPropertyStr(ctx, o, "rssi", JS_NewInt32(ctx, tmp[i].rssi));
        JS_SetPropertyStr(ctx, o, "auth", JS_NewInt32(ctx, tmp[i].authmode));
        JS_SetPropertyStr(ctx, o, "channel", JS_NewInt32(ctx, tmp[i].primary));
        JS_SetPropertyStr(ctx, o, "bssid", JS_NewString(ctx, bssid));
        JS_SetPropertyUint32(ctx, arr, (uint32_t)i, o);
    }
    return arr;
}

static JSValue js_wifi_connect(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *ssid = NULL, *pass = NULL;
    if (argc < 1) return JS_ThrowTypeError(ctx, "wifi.connect(ssid, pass?)");
    ssid = JS_ToCString(ctx, argv[0]);
    if (!ssid) return JS_EXCEPTION;
    if (argc >= 2) pass = JS_ToCString(ctx, argv[1]);

    bool ok = js_wifi_connect_now(ssid, pass);
    JS_FreeCString(ctx, ssid);
    if (pass) JS_FreeCString(ctx, pass);
    return ok ? JS_TRUE : JS_FALSE;
}

static JSValue js_wifi_disconnect(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    esp_wifi_disconnect();
    s_state = STA_IDLE;
    s_ip[0] = 0;
    return JS_TRUE;
}

static JSValue js_wifi_status(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSValue o = JS_NewObject(ctx);

    const char *state = "idle";
    switch (s_state) {
    case STA_CONNECTING: state = "connecting"; break;
    case STA_CONNECTED:  state = "connected";  break;
    case STA_FAILED:     state = "failed";     break;
    default: break;
    }
    JS_SetPropertyStr(ctx, o, "state", JS_NewString(ctx, state));
    JS_SetPropertyStr(ctx, o, "ssid", JS_NewString(ctx, s_ssid));
    JS_SetPropertyStr(ctx, o, "ip", JS_NewString(ctx, s_ip));

    int rssi = 0, ch = 0;
    if (s_state == STA_CONNECTED) {
        wifi_ap_record_t info;
        if (esp_wifi_sta_get_ap_info(&info) == ESP_OK) {
            rssi = info.rssi;
            ch = info.primary;
        }
    }
    JS_SetPropertyStr(ctx, o, "rssi", JS_NewInt32(ctx, rssi));
    JS_SetPropertyStr(ctx, o, "channel", JS_NewInt32(ctx, ch));
    return o;
}

static JSValue js_wifi_ip(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewString(ctx, s_ip);
}

/* wifi.saveConfig(ssid, pass?, tz?) -> bool */
static JSValue js_wifi_js_save_config(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *ssid = NULL, *pass = NULL;
    if (argc < 1) return JS_ThrowTypeError(ctx, "wifi.saveConfig(ssid, pass?, tz?)");
    ssid = JS_ToCString(ctx, argv[0]);
    if (!ssid) return JS_EXCEPTION;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) pass = JS_ToCString(ctx, argv[1]);
    int tz = 0;
    if (argc >= 3) JS_ToInt32(ctx, &tz, argv[2]);

    bool ok = js_wifi_save_config(ssid, pass, tz);
    JS_FreeCString(ctx, ssid);
    if (pass) JS_FreeCString(ctx, pass);
    return ok ? JS_TRUE : JS_FALSE;
}

/* wifi.loadConfig() -> {ssid, tz, hasPass} | null */
static JSValue js_wifi_js_load_config(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char ssid[33] = {0}, pass[65] = {0};
    int tz = 0;
    if (!js_wifi_load_config(ssid, sizeof(ssid), pass, sizeof(pass), &tz))
        return JS_NULL;
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "ssid", JS_NewString(ctx, ssid));
    JS_SetPropertyStr(ctx, o, "tz", JS_NewInt32(ctx, tz));
    JS_SetPropertyStr(ctx, o, "hasPass", JS_NewBool(ctx, pass[0] != 0));
    return o;
}

void js_wifi_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("startScan",    0, js_wifi_start_scan),
        JS_CFUNC_DEF("scanBusy",     0, js_wifi_scan_busy),
        JS_CFUNC_DEF("scanResults",  0, js_wifi_scan_results),
        JS_CFUNC_DEF("connect",      2, js_wifi_connect),
        JS_CFUNC_DEF("disconnect",   0, js_wifi_disconnect),
        JS_CFUNC_DEF("status",       0, js_wifi_status),
        JS_CFUNC_DEF("ip",           0, js_wifi_ip),
        JS_CFUNC_DEF("saveConfig",   3, js_wifi_js_save_config),
        JS_CFUNC_DEF("loadConfig",   0, js_wifi_js_load_config),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "wifi", obj);
    ESP_LOGI(TAG, "STA JS API ready (transfer AP unaffected)");
}