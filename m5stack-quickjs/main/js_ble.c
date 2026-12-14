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
#include "host/ble_gatt.h"
#include "host/ble_uuid.h"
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

/* GATT client state */
#define BLE_MAX_CHARS 32
#define BLE_MAX_NOTIFS 16

typedef struct {
    ble_uuid_any_t uuid;
    uint16_t val_handle;
    uint16_t def_handle;
    uint8_t properties;
} ble_char_t;

typedef struct {
    uint16_t handle;
    uint8_t data[64];
    uint8_t len;
} ble_notif_t;

static ble_char_t s_chars[BLE_MAX_CHARS];
static int s_num_chars = 0;
static bool s_discovering = false;
static bool s_discovered = false;

static uint8_t s_read_buf[128];
static int s_read_len = 0;
static int s_read_status = -1; /* -1 = idle/pending, 0 = ok, >0 = err */

static ble_notif_t s_notifs[BLE_MAX_NOTIFS];
static int s_notif_head = 0;
static int s_notif_tail = 0;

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

static int parse_uuid(const char *s, ble_uuid_any_t *out)
{
    if (!s || !s[0]) return -1;
    size_t len = strlen(s);
    /* 16-bit UUID like "ae01" or "0xae01" */
    if (len <= 6) {
        unsigned int v = 0;
        if (sscanf(s, "0x%x", &v) == 1 || sscanf(s, "0X%x", &v) == 1 || sscanf(s, "%x", &v) == 1) {
            if (v <= 0xFFFF) {
                out->u.type = BLE_UUID_TYPE_16;
                out->u16.value = (uint16_t)v;
                return 0;
            }
        }
    }
    if (ble_uuid_from_str(out, s) == 0) {
        return 0;
    }
    return -1;
}

static ble_char_t *find_char_by_uuid(const ble_uuid_any_t *target)
{
    for (int i = 0; i < s_num_chars; i++) {
        if (ble_uuid_cmp(&s_chars[i].uuid.u, &target->u) == 0) {
            return &s_chars[i];
        }
        /* Also match 16-bit UUID against 128-bit Bluetooth Base UUID */
        if (target->u.type == BLE_UUID_TYPE_16 && s_chars[i].uuid.u.type == BLE_UUID_TYPE_128) {
            uint16_t v = target->u16.value;
            const uint8_t *b = s_chars[i].uuid.u128.value;
            if (b[12] == (v & 0xFF) && b[13] == ((v >> 8) & 0xFF) && b[14] == 0 && b[15] == 0) {
                return &s_chars[i];
            }
        }
    }
    return NULL;
}

static int on_disc_chr(uint16_t conn_handle, const struct ble_gatt_error *error,
                       const struct ble_gatt_chr *chr, void *arg)
{
    if (error->status == 0 && chr != NULL) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_num_chars < BLE_MAX_CHARS) {
            s_chars[s_num_chars].uuid = chr->uuid;
            s_chars[s_num_chars].val_handle = chr->val_handle;
            s_chars[s_num_chars].def_handle = chr->def_handle;
            s_chars[s_num_chars].properties = chr->properties;
            s_num_chars++;
        }
        xSemaphoreGive(s_lock);
    } else if (error->status == BLE_HS_EDONE) {
        s_discovering = false;
        s_discovered = true;
        ESP_LOGI(TAG, "GATT discovery complete: %d characteristics", s_num_chars);
    } else {
        s_discovering = false;
        ESP_LOGW(TAG, "GATT discovery error: %d", error->status);
    }
    return 0;
}

static int on_gatt_read(uint16_t conn_handle, const struct ble_gatt_error *error,
                        struct ble_gatt_attr *attr, void *arg)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (error->status == 0 && attr && attr->om) {
        uint16_t len = OS_MBUF_PKTLEN(attr->om);
        if (len > sizeof(s_read_buf)) len = sizeof(s_read_buf);
        os_mbuf_copydata(attr->om, 0, len, s_read_buf);
        s_read_len = len;
        s_read_status = 0;
    } else {
        s_read_len = 0;
        s_read_status = error->status ? error->status : 1;
    }
    xSemaphoreGive(s_lock);
    return 0;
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
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_num_chars = 0;
            s_discovered = false;
            s_discovering = true;
            xSemaphoreGive(s_lock);
            ESP_LOGI(TAG, "connected (handle %d), discovering GATT...", s_conn_handle);
            int rc = ble_gattc_disc_all_chrs(s_conn_handle, 1, 0xFFFF, on_disc_chr, NULL);
            if (rc != 0) {
                s_discovering = false;
                ESP_LOGW(TAG, "ble_gattc_disc_all_chrs failed: %d", rc);
            }
        } else {
            ESP_LOGW(TAG, "connect failed (status %d)", event->connect.status);
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        s_connected = false;
        s_conn_handle = 0;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_num_chars = 0;
        s_discovering = false;
        s_discovered = false;
        xSemaphoreGive(s_lock);
        ESP_LOGI(TAG, "disconnected (reason %d)", event->disconnect.reason);
        break;
    case BLE_GAP_EVENT_NOTIFY_RX: {
        uint16_t len = OS_MBUF_PKTLEN(event->notify_rx.om);
        if (len > 64) len = 64;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        int next = (s_notif_head + 1) % BLE_MAX_NOTIFS;
        if (next != s_notif_tail) {
            s_notifs[s_notif_head].handle = event->notify_rx.attr_handle;
            s_notifs[s_notif_head].len = (uint8_t)len;
            os_mbuf_copydata(event->notify_rx.om, 0, len, s_notifs[s_notif_head].data);
            s_notif_head = next;
        }
        xSemaphoreGive(s_lock);
        break;
    }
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
    esp_log_level_set("NimBLE", ESP_LOG_WARN);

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
        int32_t ms = 0;
        if (JS_ToInt32(ctx, &ms, argv[0]) || ms < 0)
            return JS_ThrowTypeError(ctx, "ble.startScan(ms?)");
        s_scan_duration_ms = ms;
    } else {
        s_scan_duration_ms = 5000;
    }

    if (!ble_stack_up()) return JS_FALSE;

    if (ble_gap_disc_active()) {
        ble_gap_disc_cancel();
        s_scanning = false;
    }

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
        JS_SetPropertyStr(ctx, o, "addrType", JS_NewInt32(ctx, tmp[i].addr_type));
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

    if (argc >= 2) {
        int32_t at = 0;
        if (JS_ToInt32(ctx, &at, argv[1]) == 0 && (at == 0 || at == 1)) {
            addr.type = (uint8_t)at;
        }
    }
    if (ble_gap_disc_active()) {
        ble_gap_disc_cancel();
        s_scanning = false;
    }
    if (ble_gap_conn_active()) {
        ble_gap_conn_cancel();
    }

    struct ble_gap_conn_params cp = {
        .scan_itvl = 16, .scan_window = 16,
        .itvl_min = 12, .itvl_max = 24, .latency = 0, .supervision_timeout = 400,
        .min_ce_len = 0, .max_ce_len = 0,
    };
    int gap_rc = ble_gap_connect(BLE_OWN_ADDR_PUBLIC, &addr, 5000, &cp, ble_gap_event, NULL);
    if (gap_rc != 0) {
        ESP_LOGW(TAG, "ble_gap_connect failed rc=%d (addr_type=%d)", gap_rc, addr.type);
        return JS_ThrowTypeError(ctx, "ble_gap_connect failed (%d)", gap_rc);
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
    JS_SetPropertyStr(ctx, o, "discovered", JS_NewBool(ctx, s_discovered));
    JS_SetPropertyStr(ctx, o, "discovering", JS_NewBool(ctx, s_discovering));
    JS_SetPropertyStr(ctx, o, "chars", JS_NewInt32(ctx, s_num_chars));
    return o;
}

static JSValue js_ble_discovery_busy(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewBool(ctx, s_discovering);
}

static JSValue js_ble_characteristics(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSValue arr = JS_NewArray(ctx);
    char ubuf[BLE_UUID_STR_LEN];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_num_chars; i++) {
        JSValue o = JS_NewObject(ctx);
        ble_uuid_to_str(&s_chars[i].uuid.u, ubuf);
        JS_SetPropertyStr(ctx, o, "uuid", JS_NewString(ctx, ubuf));
        JS_SetPropertyStr(ctx, o, "handle", JS_NewInt32(ctx, s_chars[i].val_handle));
        JS_SetPropertyStr(ctx, o, "properties", JS_NewInt32(ctx, s_chars[i].properties));
        JS_SetPropertyUint32(ctx, arr, i, o);
    }
    xSemaphoreGive(s_lock);
    return arr;
}

bool js_ble_connected(void)
{
    return s_connected;
}

bool js_ble_gatt_ready(void)
{
    return s_connected && s_discovered;
}

int js_ble_write_raw(const char *uuid_str, const uint8_t *data, size_t len, bool no_resp)
{
    if (!s_connected || !uuid_str || !data) return -1;
    ble_uuid_any_t target;
    if (parse_uuid(uuid_str, &target) != 0) return -2;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    ble_char_t *chr = find_char_by_uuid(&target);
    uint16_t val_handle = chr ? chr->val_handle : 0;
    xSemaphoreGive(s_lock);

    if (!val_handle) return -3;
    if (no_resp) {
        return ble_gattc_write_no_rsp_flat(s_conn_handle, val_handle, data, len);
    }
    return ble_gattc_write_flat(s_conn_handle, val_handle, data, len, NULL, NULL);
}

static JSValue js_ble_write(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 2) return JS_ThrowTypeError(ctx, "ble.write(uuid, data, noResp?)");
    if (!s_connected) return JS_ThrowTypeError(ctx, "ble not connected");

    const char *uuid_str = JS_ToCString(ctx, argv[0]);
    if (!uuid_str) return JS_EXCEPTION;
    ble_uuid_any_t target;
    int prc = parse_uuid(uuid_str, &target);
    JS_FreeCString(ctx, uuid_str);
    if (prc != 0) return JS_ThrowTypeError(ctx, "ble.write: invalid UUID");

    xSemaphoreTake(s_lock, portMAX_DELAY);
    ble_char_t *chr = find_char_by_uuid(&target);
    uint16_t val_handle = chr ? chr->val_handle : 0;
    uint8_t props = chr ? chr->properties : 0;
    xSemaphoreGive(s_lock);

    if (!val_handle) return JS_ThrowTypeError(ctx, "ble.write: characteristic not found");

    uint8_t stack_buf[128];
    const uint8_t *data_ptr = NULL;
    size_t data_len = 0;
    bool free_str = false;
    const char *str_ptr = NULL;

    size_t offset = 0, byte_len = 0, bpe = 0;
    JSValue ab = JS_GetTypedArrayBuffer(ctx, argv[1], &offset, &byte_len, &bpe);
    if (!JS_IsException(ab)) {
        size_t ab_size = 0;
        uint8_t *raw = JS_GetArrayBuffer(ctx, &ab_size, ab);
        if (raw && offset + byte_len <= ab_size) {
            data_ptr = raw + offset;
            data_len = byte_len;
        }
        JS_FreeValue(ctx, ab);
    } else {
        /* Clear exception from JS_GetTypedArrayBuffer */
        JS_FreeValue(ctx, JS_GetException(ctx));
        size_t ab_size = 0;
        uint8_t *raw = JS_GetArrayBuffer(ctx, &ab_size, argv[1]);
        if (raw) {
            data_ptr = raw;
            data_len = ab_size;
        } else {
            JS_FreeValue(ctx, JS_GetException(ctx));
            if (JS_IsArray(ctx, argv[1])) {
                JSValue len_v = JS_GetPropertyStr(ctx, argv[1], "length");
                uint32_t arr_len = 0;
                JS_ToUint32(ctx, &arr_len, len_v);
                JS_FreeValue(ctx, len_v);
                if (arr_len > sizeof(stack_buf)) arr_len = sizeof(stack_buf);
                for (uint32_t i = 0; i < arr_len; i++) {
                    JSValue el = JS_GetPropertyUint32(ctx, argv[1], i);
                    int32_t iv = 0;
                    JS_ToInt32(ctx, &iv, el);
                    JS_FreeValue(ctx, el);
                    stack_buf[i] = (uint8_t)(iv & 0xFF);
                }
                data_ptr = stack_buf;
                data_len = arr_len;
            } else if (JS_IsString(argv[1])) {
                str_ptr = JS_ToCStringLen(ctx, &data_len, argv[1]);
                data_ptr = (const uint8_t *)str_ptr;
                free_str = true;
            }
        }
    }

    if (!data_ptr) return JS_ThrowTypeError(ctx, "ble.write: data must be Uint8Array, ArrayBuffer, Array, or string");

    bool no_resp = (argc >= 3) ? JS_ToBool(ctx, argv[2])
                               : ((props & BLE_GATT_CHR_PROP_WRITE_NO_RSP) && !(props & BLE_GATT_CHR_PROP_WRITE));

    int rc;
    if (no_resp) {
        rc = ble_gattc_write_no_rsp_flat(s_conn_handle, val_handle, data_ptr, data_len);
    } else {
        rc = ble_gattc_write_flat(s_conn_handle, val_handle, data_ptr, data_len, NULL, NULL);
    }

    if (free_str && str_ptr) JS_FreeCString(ctx, str_ptr);
    return JS_NewBool(ctx, rc == 0);
}

static JSValue js_ble_read(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_ThrowTypeError(ctx, "ble.read(uuid)");
    if (!s_connected) return JS_ThrowTypeError(ctx, "ble not connected");

    const char *uuid_str = JS_ToCString(ctx, argv[0]);
    if (!uuid_str) return JS_EXCEPTION;
    ble_uuid_any_t target;
    int prc = parse_uuid(uuid_str, &target);
    JS_FreeCString(ctx, uuid_str);
    if (prc != 0) return JS_ThrowTypeError(ctx, "ble.read: invalid UUID");

    xSemaphoreTake(s_lock, portMAX_DELAY);
    ble_char_t *chr = find_char_by_uuid(&target);
    uint16_t val_handle = chr ? chr->val_handle : 0;
    s_read_status = -1;
    s_read_len = 0;
    xSemaphoreGive(s_lock);

    if (!val_handle) return JS_ThrowTypeError(ctx, "ble.read: characteristic not found");

    int rc = ble_gattc_read(s_conn_handle, val_handle, on_gatt_read, NULL);
    return JS_NewBool(ctx, rc == 0);
}

static JSValue js_ble_read_result(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int st = s_read_status;
    int len = s_read_len;
    uint8_t tmp[128];
    if (st == 0 && len > 0) memcpy(tmp, s_read_buf, len);
    xSemaphoreGive(s_lock);

    if (st != 0) return JS_NULL;
    return JS_NewArrayBufferCopy(ctx, tmp, len);
}

static JSValue js_ble_subscribe(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_ThrowTypeError(ctx, "ble.subscribe(uuid)");
    if (!s_connected) return JS_ThrowTypeError(ctx, "ble not connected");

    const char *uuid_str = JS_ToCString(ctx, argv[0]);
    if (!uuid_str) return JS_EXCEPTION;
    ble_uuid_any_t target;
    int prc = parse_uuid(uuid_str, &target);
    JS_FreeCString(ctx, uuid_str);
    if (prc != 0) return JS_ThrowTypeError(ctx, "ble.subscribe: invalid UUID");

    xSemaphoreTake(s_lock, portMAX_DELAY);
    ble_char_t *chr = find_char_by_uuid(&target);
    uint16_t val_handle = chr ? chr->val_handle : 0;
    xSemaphoreGive(s_lock);

    if (!val_handle) return JS_ThrowTypeError(ctx, "ble.subscribe: characteristic not found");

    /* Write 0x0001 to CCCD (standard handle + 1) */
    uint8_t cccd[2] = {0x01, 0x00};
    int rc = ble_gattc_write_flat(s_conn_handle, val_handle + 1, cccd, 2, NULL, NULL);
    return JS_NewBool(ctx, rc == 0);
}

static JSValue js_ble_notifications(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSValue arr = JS_NewArray(ctx);
    int idx = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    while (s_notif_tail != s_notif_head) {
        ble_notif_t *n = &s_notifs[s_notif_tail];
        JSValue o = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, o, "handle", JS_NewInt32(ctx, n->handle));
        JS_SetPropertyStr(ctx, o, "data", JS_NewArrayBufferCopy(ctx, n->data, n->len));
        JS_SetPropertyUint32(ctx, arr, idx++, o);
        s_notif_tail = (s_notif_tail + 1) % BLE_MAX_NOTIFS;
    }
    xSemaphoreGive(s_lock);
    return arr;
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
        JS_CFUNC_DEF("connect",         2, js_ble_connect),
        JS_CFUNC_DEF("disconnect",      0, js_ble_disconnect),
        JS_CFUNC_DEF("status",          0, js_ble_status),
        JS_CFUNC_DEF("discoveryBusy",   0, js_ble_discovery_busy),
        JS_CFUNC_DEF("characteristics", 0, js_ble_characteristics),
        JS_CFUNC_DEF("write",           3, js_ble_write),
        JS_CFUNC_DEF("read",            1, js_ble_read),
        JS_CFUNC_DEF("readResult",      0, js_ble_read_result),
        JS_CFUNC_DEF("subscribe",       1, js_ble_subscribe),
        JS_CFUNC_DEF("notifications",   0, js_ble_notifications),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "ble", obj);
    ESP_LOGI(TAG, "registered (lazy — stack starts on first use)");
}
