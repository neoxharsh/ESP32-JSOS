/*
 * M5Stack QuickJS OS — Bluetooth LE (see js_ble.h)
 *
 * NimBLE host+controller, lazily initialized on first JS use (saves ~45 KB
 * of internal RAM for apps that never touch BLE). Scan results and
 * connection state are collected in NimBLE/host-task context and guarded
 * by a mutex; JS polls from the app loop.
 */

#include <string.h>
#include <stdio.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"

#include "js_ble.h"

/* Not publicly headered in IDF v5.3 (the NimBLE examples declare it too). */
void ble_store_config_init(void);

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-ble";

#define BLE_MAX_RESULTS 32

typedef struct {
    char addr[18];        /* "AA:BB:CC:DD:EE:FF" */
    uint8_t addr_type;    /* BLE_ADDR_PUBLIC / BLE_ADDR_RANDOM */
    int8_t rssi;
    char name[32];
} ble_result_t;

static bool s_inited = false;
static bool s_ready = false;        /* host synced */
static bool s_scanning = false;
static bool s_pending_scan = false;
static int s_scan_duration_ms = 5000;
static bool s_connected = false;
static char s_conn_addr[18] = {0};
static uint16_t s_conn_handle = 0;

static ble_result_t s_results[BLE_MAX_RESULTS];
static int s_num_results = 0;
static SemaphoreHandle_t s_lock = NULL;

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static void addr_to_str(const ble_addr_t *a, char *out)
{
    /* NimBLE stores addresses little-endian in val[]. */
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
             a->val[5], a->val[4], a->val[3], a->val[2], a->val[1], a->val[0]);
}

static int str_to_addr(const char *s, ble_addr_t *a)
{
    unsigned int b[6];
    if (sscanf(s, "%02x:%02x:%02x:%02x:%02x:%02x",
               &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) {
        return -1;
    }
    a->type = BLE_ADDR_PUBLIC;
    for (int i = 0; i < 6; i++) {
        a->val[5 - i] = (uint8_t)b[i];   /* human order -> little-endian */
    }
    return 0;
}

/* Extract the device name from an advertising report, if present. */
static void adv_name(const uint8_t *data, int len, char *out, size_t outsz)
{
    out[0] = 0;
    int i = 0;
    while (i + 1 < len) {
        uint8_t l = data[i];
        if (l == 0) break;
        uint8_t type = data[i + 1];
        if ((type == 0x08 || type == 0x09) && l >= 2) {  /* complete/short name */
            size_t n = l - 1;
            if (n > outsz - 1) n = outsz - 1;
            memcpy(out, data + i + 2, n);
            out[n] = 0;
            return;
        }
        i += l + 1;
    }
}

/* ------------------------------------------------------------------ */
/* GAP event callback (runs in the NimBLE host task)                   */
/* ------------------------------------------------------------------ */

static int ble_gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_DISC: {
        struct ble_gap_disc_desc *d = &event->disc;
        char addr[18];
        addr_to_str(&d->addr, addr);

        xSemaphoreTake(s_lock, portMAX_DELAY);
        int found = -1;
        for (int i = 0; i < s_num_results; i++) {
            if (strcmp(s_results[i].addr, addr) == 0) { found = i; break; }
        }
        if (found < 0 && s_num_results < BLE_MAX_RESULTS) {
            found = s_num_results++;
            memset(&s_results[found], 0, sizeof(ble_result_t));
            strncpy(s_results[found].addr, addr, sizeof(s_results[found].addr) - 1);
            s_results[found].addr_type = d->addr.type;
        }
        if (found >= 0) {
            s_results[found].rssi = d->rssi;
            char name[32];
            adv_name(d->data, d->length_data, name, sizeof(name));
            if (name[0]) {
                strncpy(s_results[found].name, name, sizeof(s_results[found].name) - 1);
            }
        }
        xSemaphoreGive(s_lock);
        break;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
        s_scanning = false;
        ESP_LOGI(TAG, "scan complete");
        break;
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            s_connected = true;
            s_conn_handle = event->connect.conn_handle;
            ESP_LOGI(TAG, "connected (handle %d)", s_conn_handle);
        } else {
            ESP_LOGW(TAG, "connect failed (status %d)", event->connect.status);
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        s_connected = false;
        s_conn_handle = 0;
        ESP_LOGI(TAG, "disconnected (reason %d)", event->disconnect.reason);
        break;
    default:
        break;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Stack init                                                          */
/* ------------------------------------------------------------------ */

static void ble_host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void ble_on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    s_ready = true;
    ESP_LOGI(TAG, "BLE host synced");
    if (s_pending_scan) {
        s_pending_scan = false;
        struct ble_gap_disc_params p = {
            .itvl = 16, .window = 16, .filter_policy = 0,
            .limited = 0, .passive = 1, .filter_duplicates = 1,
        };
        s_scanning = true;
        ble_gap_disc(BLE_OWN_ADDR_PUBLIC, s_scan_duration_ms, &p, ble_gap_event, NULL);
    }
}

static void ble_on_reset(int reason)
{
    ESP_LOGE(TAG, "BLE host reset (reason %d)", reason);
    s_ready = false;
    s_connected = false;
    s_scanning = false;
}

static bool ble_stack_up(void)
{
    if (s_inited) return true;

    s_lock = xSemaphoreCreateMutex();   /* created before any callback fires */

    int rc = nimble_port_init();
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed (%d)", rc);
        return false;
    }
    ble_hs_cfg.reset_cb = ble_on_reset;
    ble_hs_cfg.sync_cb = ble_on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_svc_gap_device_name_set("M5JSOS");
    ble_store_config_init();
    nimble_port_freertos_init(ble_host_task);

    s_inited = true;
    ESP_LOGI(TAG, "BLE stack starting...");
    return true;
}

/* ------------------------------------------------------------------ */
/* JS bindings                                                         */
/* ------------------------------------------------------------------ */

static JSValue js_ble_init_fn(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewBool(ctx, ble_stack_up());
}

static JSValue js_ble_ready(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewBool(ctx, s_ready);
}

static JSValue js_ble_start_scan(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc >= 1) {
        int ms;
        if (JS_ToInt32(ctx, &ms, argv[0]) || ms < 0)
            return JS_ThrowTypeError(ctx, "ble.startScan(ms?)");
        s_scan_duration_ms = ms;
    } else {
        s_scan_duration_ms = 5000;
    }

    if (!ble_stack_up()) return JS_FALSE;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_num_results = 0;
    xSemaphoreGive(s_lock);

    if (!s_ready) {
        s_pending_scan = true;   /* ble_on_sync will start it */
        return JS_TRUE;
    }

    struct ble_gap_disc_params p = {
        .itvl = 16, .window = 16, .filter_policy = 0,
        .limited = 0, .passive = 1, .filter_duplicates = 1,
    };
    s_scanning = true;
    if (ble_gap_disc(BLE_OWN_ADDR_PUBLIC, s_scan_duration_ms, &p, ble_gap_event, NULL) != 0) {
        s_scanning = false;
        return JS_ThrowTypeError(ctx, "ble.startScan failed");
    }
    return JS_TRUE;
}

static JSValue js_ble_scan_busy(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewBool(ctx, s_scanning);
}

static JSValue js_ble_stop_scan(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    ble_gap_disc_cancel();
    s_scanning = false;
    s_pending_scan = false;
    return JS_TRUE;
}

static JSValue js_ble_scan_results(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_num_results;
    ble_result_t tmp[BLE_MAX_RESULTS];
    memcpy(tmp, s_results, sizeof(tmp[0]) * (n > 0 ? n : 1));
    xSemaphoreGive(s_lock);

    if (n <= 0) return JS_NULL;

    JSValue arr = JS_NewArray(ctx);
    for (int i = 0; i < n; i++) {
        JSValue o = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, o, "address", JS_NewString(ctx, tmp[i].addr));
        JS_SetPropertyStr(ctx, o, "rssi", JS_NewInt32(ctx, tmp[i].rssi));
        JS_SetPropertyStr(ctx, o, "name", JS_NewString(ctx, tmp[i].name));
        JS_SetPropertyUint32(ctx, arr, (uint32_t)i, o);
    }
    return arr;
}

static JSValue js_ble_connect(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_ThrowTypeError(ctx, "ble.connect(\"AA:BB:CC:DD:EE:FF\")");
    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s) return JS_EXCEPTION;

    ble_addr_t addr;
    int rc = str_to_addr(s, &addr);
    if (rc == 0) {
        /* Remember the address for status(); use the type seen while
         * scanning, if known. */
        strncpy(s_conn_addr, s, sizeof(s_conn_addr) - 1);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        for (int i = 0; i < s_num_results; i++) {
            if (strcmp(s_results[i].addr, s) == 0) {
                addr.type = s_results[i].addr_type;
                break;
            }
        }
        xSemaphoreGive(s_lock);
    }
    JS_FreeCString(ctx, s);
    if (rc != 0) return JS_ThrowTypeError(ctx, "ble.connect: bad address format");

    if (!ble_stack_up() || !s_ready)
        return JS_ThrowTypeError(ctx, "ble not ready — call ble.init() first");
    if (s_connected)
        return JS_ThrowTypeError(ctx, "already connected — ble.disconnect() first");

    struct ble_gap_conn_params cp = {
        .itvl_min = 24, .itvl_max = 40, .latency = 0, .supervision_timeout = 100,
    };
    if (ble_gap_connect(BLE_OWN_ADDR_PUBLIC, &addr, 5000, &cp, ble_gap_event, NULL) != 0) {
        return JS_ThrowTypeError(ctx, "ble_gap_connect failed");
    }
    return JS_TRUE;
}

static JSValue js_ble_disconnect(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (s_connected && s_conn_handle) {
        ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
    }
    return JS_TRUE;
}

static JSValue js_ble_status(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSValue o = JS_NewObject(ctx);
    const char *state = "off";
    if (!s_inited)        state = "off";
    else if (s_connected) state = "connected";
    else if (s_scanning)  state = "scanning";
    else if (s_ready)     state = "ready";
    JS_SetPropertyStr(ctx, o, "state", JS_NewString(ctx, state));
    JS_SetPropertyStr(ctx, o, "address", JS_NewString(ctx, s_connected ? s_conn_addr : ""));
    return o;
}

void js_ble_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("init",        0, js_ble_init_fn),
        JS_CFUNC_DEF("ready",       0, js_ble_ready),
        JS_CFUNC_DEF("startScan",   1, js_ble_start_scan),
        JS_CFUNC_DEF("scanBusy",    0, js_ble_scan_busy),
        JS_CFUNC_DEF("stopScan",    0, js_ble_stop_scan),
        JS_CFUNC_DEF("scanResults", 0, js_ble_scan_results),
        JS_CFUNC_DEF("connect",     1, js_ble_connect),
        JS_CFUNC_DEF("disconnect",  0, js_ble_disconnect),
        JS_CFUNC_DEF("status",      0, js_ble_status),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "ble", obj);
    ESP_LOGI(TAG, "registered (lazy — stack starts on first use)");
}
