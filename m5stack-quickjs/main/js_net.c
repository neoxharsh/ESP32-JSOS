/*
 * M5Stack QuickJS OS — network client helpers (see js_net.h)
 *
 * Rebuilt Dec 12 on esp_http_client: adds HTTPS (mbedTLS + Mozilla CA bundle)
 * so JSON APIs like Open-Meteo are reachable, plus POST and getJSON.
 * net.get()'s result shape is unchanged for existing apps.
 */

#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netdb.h>
#include <unistd.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"

#include "js_net.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-net";

#define BODY_CAP (256 * 1024)   /* default max body for net.get/post (growable, PSRAM-preferred) */
#define BYTES_CAP_DEF (512 * 1024)
#define BYTES_CAP_MAX (1024 * 1024)
#define TIMEOUT_DEF 5000
#define TIMEOUT_MAX 60000       /* keep under the 120 s freeze watchdog */

/* Resolve host -> sockaddr_in (IPv4). Used by tcping. */
static bool resolve(const char *host, int port, struct sockaddr_in *sa)
{
    memset(sa, 0, sizeof(*sa));
    sa->sin_family = AF_INET;
    sa->sin_port = htons((uint16_t)port);
    struct hostent *he = gethostbyname(host);
    if (he && he->h_addrtype == AF_INET && he->h_addr_list[0]) {
        memcpy(&sa->sin_addr, he->h_addr_list[0], sizeof(sa->sin_addr));
        return true;
    }
    u32_t ip = inet_addr(host);
    if (ip != INADDR_NONE) {
        sa->sin_addr.s_addr = ip;
        return true;
    }
    return false;
}

/* Non-blocking connect with timeout. Returns 0 on success, -1 timeout,
 * -2 error. Socket left open (caller closes). */
static int connect_timed(int sock, const struct sockaddr_in *sa, int timeout_ms)
{
    int fl = fcntl(sock, F_GETFL, 0);
    fcntl(sock, F_SETFL, fl | O_NONBLOCK);
    int r = connect(sock, (const struct sockaddr *)sa, sizeof(*sa));
    if (r == 0) {
        fcntl(sock, F_SETFL, fl);           /* back to blocking */
        return 0;
    }
    if (errno != EINPROGRESS) return -2;

    fd_set wf;
    FD_ZERO(&wf);
    FD_SET(sock, &wf);
    struct timeval tv = { .tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000 };
    int sr = select(sock + 1, NULL, &wf, NULL, &tv);
    if (sr <= 0) return -1;                 /* timeout */

    int err = 0;
    socklen_t el = sizeof(err);
    getsockopt(sock, SOL_SOCKET, SO_ERROR, &err, &el);
    if (err != 0) return -2;
    fcntl(sock, F_SETFL, fl);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Core request (http + https)                                         */
/* ------------------------------------------------------------------ */

typedef struct {
    char *buf;
    int   len;
    int   cap;
    int   max_cap;
    bool  growable;
    bool  truncated;
    FILE *fp;
} http_buf_t;

static esp_err_t http_ev_cb(esp_http_client_event_t *evt)
{
    http_buf_t *hb = (http_buf_t *)evt->user_data;
    if (!hb) return ESP_OK;

    if (evt->event_id == HTTP_EVENT_REDIRECT) {
        hb->len = 0;
        hb->truncated = false;
        if (hb->fp) {
            fseek(hb->fp, 0, SEEK_SET);
            ftruncate(fileno(hb->fp), 0);
        } else if (hb->buf) {
            hb->buf[0] = '\0';
        }
    } else if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data && evt->data_len > 0) {
        if (hb->truncated) return ESP_OK;
        if (hb->fp) {
            if (hb->len + evt->data_len > hb->max_cap) {
                hb->truncated = true;
                return ESP_FAIL;
            }
            if (fwrite(evt->data, 1, (size_t)evt->data_len, hb->fp) != (size_t)evt->data_len) {
                hb->truncated = true;
                return ESP_FAIL;
            }
            hb->len += evt->data_len;
            return ESP_OK;
        }
        if (!hb->buf) return ESP_OK;
        int need = hb->len + evt->data_len + 1;
        if (need > hb->cap) {
            if (!hb->growable || need > hb->max_cap + 1) {
                if (hb->growable) {
                    hb->truncated = true;
                    return ESP_FAIL;
                }
                int avail = hb->cap - hb->len;
                if (avail > 0) {
                    memcpy(hb->buf + hb->len, evt->data, (size_t)avail);
                    hb->len += avail;
                    hb->buf[hb->len] = '\0';
                }
                return ESP_OK;
            }
            int new_cap = hb->cap ? hb->cap : 16384;
            while (new_cap < need) {
                if (new_cap >= hb->max_cap + 1) { new_cap = hb->max_cap + 1; break; }
                new_cap *= 2;
            }
            if (new_cap > hb->max_cap + 1) new_cap = hb->max_cap + 1;
            char *nb = heap_caps_realloc(hb->buf, (size_t)new_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!nb) nb = heap_caps_realloc(hb->buf, (size_t)new_cap, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            if (!nb) {
                hb->truncated = true;
                return ESP_FAIL;
            }
            hb->buf = nb;
            hb->cap = new_cap - 1;
        }
        memcpy(hb->buf + hb->len, evt->data, (size_t)evt->data_len);
        hb->len += evt->data_len;
        hb->buf[hb->len] = '\0';
    }
    return ESP_OK;
}

typedef enum { REQ_TEXT = 0, REQ_BYTES = 1, REQ_FILE = 2 } req_mode_t;

/* Plain-C result of one request. Owned buffers; no JS context involved, so the
 * core is safe to run on a worker task (async API). */
typedef struct {
    bool  ok;
    bool  truncated;
    int   status;
    int   ms;
    int   len;
    char *buf;          /* REQ_TEXT / REQ_BYTES payload, NUL-terminated (owned) */
    char  path[192];    /* REQ_FILE destination */
    char  error[80];
} net_result_t;

static void net_result_free(net_result_t *r)
{
    if (r->buf) heap_caps_free(r->buf);
    r->buf = NULL;
}

/* Blocking request core shared by the sync and async APIs. */
static void net_perform(const char *url, const char *method, const char *body,
                        const char *contentType, int timeout_ms,
                        req_mode_t mode, int max_bytes, const char *dest_path,
                        net_result_t *out)
{
    memset(out, 0, sizeof(*out));
    int64_t t0 = esp_timer_get_time();

    if (!url || (strncasecmp(url, "http://", 7) && strncasecmp(url, "https://", 8))) {
        snprintf(out->error, sizeof(out->error), "bad url (need http:// or https://)");
        return;
    }
    if (timeout_ms < 200) timeout_ms = 200;
    if (timeout_ms > TIMEOUT_MAX) timeout_ms = TIMEOUT_MAX;
    if (max_bytes <= 0) max_bytes = (mode == REQ_TEXT) ? BODY_CAP : BYTES_CAP_DEF;
    if (max_bytes > BYTES_CAP_MAX) max_bytes = BYTES_CAP_MAX;

    http_buf_t hb = { 0 };
    hb.max_cap = max_bytes;
    char full_path[192] = {0};

    if (mode == REQ_FILE) {
        if (!dest_path || !dest_path[0]) {
            snprintf(out->error, sizeof(out->error), "bad path");
            return;
        }
        if (dest_path[0] == '/') snprintf(full_path, sizeof(full_path), "%s", dest_path);
        else                     snprintf(full_path, sizeof(full_path), "/storage/%s", dest_path);
        hb.fp = fopen(full_path, "wb");
        if (!hb.fp) {
            snprintf(out->error, sizeof(out->error), "cannot open file");
            return;
        }
    } else {
        /* Start small and grow on demand (doubling, PSRAM-preferred) so large
         * JSON bodies work without wasting RAM on every request. */
        int init_cap = 16384;
        if (init_cap > max_bytes) init_cap = max_bytes;
        hb.buf = heap_caps_malloc((size_t)init_cap + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!hb.buf) hb.buf = heap_caps_malloc((size_t)init_cap + 1, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (!hb.buf) {
            snprintf(out->error, sizeof(out->error), "oom");
            return;
        }
        hb.buf[0] = '\0';
        hb.cap = init_cap;
        hb.growable = true;   /* text and bytes both grow up to max_bytes */
    }

    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = timeout_ms,
        .user_agent = "M5OS/1.1",
        .buffer_size = 4096,
        .buffer_size_tx = 1024,
        .max_redirection_count = 6,
        .keep_alive_enable = false,
        /* IDF 5.3 esp-tls requires an explicit verification method; attach
         * the full Mozilla CA bundle (mmap'd from flash rodata). */
        .crt_bundle_attach = esp_crt_bundle_attach,
        .cert_pem = NULL,
        .event_handler = http_ev_cb,
        .user_data = &hb,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        if (hb.fp) { fclose(hb.fp); unlink(full_path); }
        if (hb.buf) heap_caps_free(hb.buf);
        snprintf(out->error, sizeof(out->error), "client init failed (OOM?)");
        return;
    }

    if (method && strcmp(method, "POST") == 0) {
        esp_http_client_set_method(client, HTTP_METHOD_POST);
        if (contentType) esp_http_client_set_header(client, "Content-Type", contentType);
        if (body) esp_http_client_set_post_field(client, body, (int)strlen(body));
    }

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);

    int64_t ms = (esp_timer_get_time() - t0) / 1000;
    esp_http_client_cleanup(client);
    if (hb.fp) fclose(hb.fp);

    out->ms = (int)ms;

    if (err != ESP_OK || hb.truncated) {
        ESP_LOGW(TAG, "http_req %s failed: %s%s", url, esp_err_to_name(err),
                 hb.truncated ? " (too large/write err)" : "");
        if (mode == REQ_FILE) unlink(full_path);
        if (hb.buf) heap_caps_free(hb.buf);
        out->truncated = hb.truncated;
        snprintf(out->error, sizeof(out->error), "%s",
                 hb.truncated ? "body exceeds maxBytes" : esp_err_to_name(err));
        return;
    }

    out->ok = true;
    out->status = status;
    out->len = hb.len;
    if (mode == REQ_FILE) {
        snprintf(out->path, sizeof(out->path), "%s", full_path);
    } else {
        out->buf = hb.buf;          /* ownership moves to the result */
    }
}

static JSValue net_result_to_js(JSContext *ctx, const net_result_t *r, req_mode_t mode)
{
    JSValue result = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, result, "ms", JS_NewInt32(ctx, r->ms));
    if (!r->ok) {
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error", JS_NewString(ctx, r->error));
        return result;
    }
    JS_SetPropertyStr(ctx, result, "ok", JS_TRUE);
    JS_SetPropertyStr(ctx, result, "status", JS_NewInt32(ctx, r->status));
    JS_SetPropertyStr(ctx, result, "bytes", JS_NewInt32(ctx, r->len));
    if (mode == REQ_BYTES) {
        JS_SetPropertyStr(ctx, result, "data",
                         JS_NewArrayBufferCopy(ctx, (const uint8_t *)r->buf, (size_t)r->len));
    } else if (mode == REQ_FILE) {
        JS_SetPropertyStr(ctx, result, "path", JS_NewString(ctx, r->path));
    } else {
        JS_SetPropertyStr(ctx, result, "body", JS_NewStringLen(ctx, r->buf, (size_t)r->len));
    }
    return result;
}

/* Shared blocking helper for text, binary ArrayBuffer, and file download. */
static JSValue http_req(JSContext *ctx, const char *url, const char *method,
                        const char *body, const char *contentType, int timeout_ms,
                        req_mode_t mode, int max_bytes, const char *dest_path)
{
    net_result_t res;
    net_perform(url, method, body, contentType, timeout_ms, mode, max_bytes, dest_path, &res);
    JSValue result = net_result_to_js(ctx, &res, mode);
    net_result_free(&res);
    return result;
}

/* net.get(url, timeoutMs?, maxBytes?) -> {ok, status, body, bytes, ms, error} */
static JSValue js_net_get(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *url = JS_ToCString(ctx, argv[0]);
    if (!url) return JS_EXCEPTION;
    int timeout_ms = TIMEOUT_DEF;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) JS_ToInt32(ctx, &timeout_ms, argv[1]);
    int max_bytes = BODY_CAP;
    if (argc >= 3 && !JS_IsUndefined(argv[2])) JS_ToInt32(ctx, &max_bytes, argv[2]);
    JSValue r = http_req(ctx, url, "GET", NULL, NULL, timeout_ms, REQ_TEXT, max_bytes, NULL);
    JS_FreeCString(ctx, url);
    return r;
}

/* net.getBytes(url, timeoutMs?, maxBytes?) -> {ok, status, data(ArrayBuffer), bytes, ms, error} */
static JSValue js_net_get_bytes(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_ThrowTypeError(ctx, "net.getBytes(url, timeoutMs?, maxBytes?)");
    const char *url = JS_ToCString(ctx, argv[0]);
    if (!url) return JS_EXCEPTION;
    int timeout_ms = 12000;
    int max_bytes = BYTES_CAP_DEF;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) JS_ToInt32(ctx, &timeout_ms, argv[1]);
    if (argc >= 3 && !JS_IsUndefined(argv[2])) JS_ToInt32(ctx, &max_bytes, argv[2]);
    JSValue r = http_req(ctx, url, "GET", NULL, NULL, timeout_ms, REQ_BYTES, max_bytes, NULL);
    JS_FreeCString(ctx, url);
    return r;
}

/* net.download(url, path, timeoutMs?, maxBytes?) -> {ok, status, path, bytes, ms, error} */
static JSValue js_net_download(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 2) return JS_ThrowTypeError(ctx, "net.download(url, path, timeoutMs?, maxBytes?)");
    const char *url = JS_ToCString(ctx, argv[0]);
    const char *path = JS_ToCString(ctx, argv[1]);
    if (!url || !path) {
        JS_FreeCString(ctx, url); JS_FreeCString(ctx, path);
        return JS_EXCEPTION;
    }
    int timeout_ms = 15000;
    int max_bytes = BYTES_CAP_DEF;
    if (argc >= 3 && !JS_IsUndefined(argv[2])) JS_ToInt32(ctx, &timeout_ms, argv[2]);
    if (argc >= 4 && !JS_IsUndefined(argv[3])) JS_ToInt32(ctx, &max_bytes, argv[3]);
    JSValue r = http_req(ctx, url, "GET", NULL, NULL, timeout_ms, REQ_FILE, max_bytes, path);
    JS_FreeCString(ctx, url);
    JS_FreeCString(ctx, path);
    return r;
}

/* net.post(url, body, contentType?, timeoutMs?, maxBytes?) -> {ok, status, body, bytes, ms, error} */
static JSValue js_net_post(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 2) return JS_ThrowTypeError(ctx, "net.post(url, body, contentType?, timeoutMs?, maxBytes?)");
    const char *url = JS_ToCString(ctx, argv[0]);
    const char *body = JS_ToCString(ctx, argv[1]);
    if (!url || !body) {
        JS_FreeCString(ctx, url); JS_FreeCString(ctx, body);
        return JS_EXCEPTION;
    }
    const char *ct = (argc >= 3 && !JS_IsUndefined(argv[2])) ? JS_ToCString(ctx, argv[2]) : NULL;
    int timeout_ms = TIMEOUT_DEF;
    if (argc >= 4 && !JS_IsUndefined(argv[3])) JS_ToInt32(ctx, &timeout_ms, argv[3]);
    int max_bytes = BODY_CAP;
    if (argc >= 5 && !JS_IsUndefined(argv[4])) JS_ToInt32(ctx, &max_bytes, argv[4]);
    JSValue r = http_req(ctx, url, "POST", body, ct ? ct : "application/octet-stream",
                         timeout_ms, REQ_TEXT, max_bytes, NULL);
    JS_FreeCString(ctx, ct);
    JS_FreeCString(ctx, url);
    JS_FreeCString(ctx, body);
    return r;
}

/* net.getJSON(url, timeoutMs?) -> {ok, data, status, ms, error}
 * data = JSON.parse(body) or null. */
static JSValue js_net_get_json(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *url = JS_ToCString(ctx, argv[0]);
    if (!url) return JS_EXCEPTION;
    int timeout_ms = TIMEOUT_DEF;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) JS_ToInt32(ctx, &timeout_ms, argv[1]);

    JSValue r = http_req(ctx, url, "GET", NULL, NULL, timeout_ms, REQ_TEXT, BODY_CAP, NULL);
    JS_FreeCString(ctx, url);

    JSValue out = JS_NewObject(ctx);
    JSValue okv = JS_GetPropertyStr(ctx, r, "ok");
    bool ok = (JS_ToBool(ctx, okv) == 1);
    JS_FreeValue(ctx, okv);
    JS_SetPropertyStr(ctx, out, "ok", ok ? JS_TRUE : JS_FALSE);
    JS_SetPropertyStr(ctx, out, "status", JS_GetPropertyStr(ctx, r, "status"));
    JS_SetPropertyStr(ctx, out, "ms", JS_GetPropertyStr(ctx, r, "ms"));

    JSValue data = JS_NULL;
    if (ok) {
        JSValue errv = JS_GetPropertyStr(ctx, r, "error");
        if (!JS_IsUndefined(errv) && !JS_IsNull(errv)) {
            JS_SetPropertyStr(ctx, out, "error", errv);
        } else {
            JS_FreeValue(ctx, errv);
        }
        JSValue bodyv = JS_GetPropertyStr(ctx, r, "body");
        JSValue glo = JS_GetGlobalObject(ctx);
        JSValue json = JS_GetPropertyStr(ctx, glo, "JSON");
        JSValue parse = JS_GetPropertyStr(ctx, json, "parse");
        if (JS_IsFunction(ctx, parse)) {
            JSValue parsed = JS_Call(ctx, parse, json, 1, &bodyv);
            if (JS_IsException(parsed)) {
                JS_FreeValue(ctx, JS_GetException(ctx));
                JS_SetPropertyStr(ctx, out, "error", JS_NewString(ctx, "JSON parse failed"));
            } else {
                data = parsed;
            }
        } else {
            JS_SetPropertyStr(ctx, out, "error", JS_NewString(ctx, "no JSON.parse"));
        }
        JS_FreeValue(ctx, parse); JS_FreeValue(ctx, json); JS_FreeValue(ctx, glo);
        JS_FreeValue(ctx, bodyv);
    } else {
        JS_SetPropertyStr(ctx, out, "error", JS_GetPropertyStr(ctx, r, "error"));
    }
    JS_SetPropertyStr(ctx, out, "data", data);
    JS_FreeValue(ctx, r);
    return out;
}

/* net.tcping(host, port?, timeoutMs?) -> {ok, ms, error} */
static JSValue js_net_tcping(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *host = JS_ToCString(ctx, argv[0]);
    if (!host) return JS_EXCEPTION;
    int port = 80;
    if (argc >= 2) JS_ToInt32(ctx, &port, argv[1]);
    int timeout_ms = 3000;
    if (argc >= 3) JS_ToInt32(ctx, &timeout_ms, argv[2]);

    JSValue result = JS_NewObject(ctx);
    struct sockaddr_in sa;
    if (!resolve(host, port, &sa)) {
        JS_FreeCString(ctx, host);
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error", JS_NewString(ctx, "DNS failed"));
        return result;
    }
    int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock < 0) {
        JS_FreeCString(ctx, host);
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error", JS_NewString(ctx, "socket() failed"));
        return result;
    }
    int64_t t0 = esp_timer_get_time();
    int cr = connect_timed(sock, &sa, timeout_ms);
    int64_t ms = (esp_timer_get_time() - t0) / 1000;
    close(sock);
    JS_FreeCString(ctx, host);

    JS_SetPropertyStr(ctx, result, "ok", cr == 0 ? JS_TRUE : JS_FALSE);
    JS_SetPropertyStr(ctx, result, "ms", JS_NewInt32(ctx, (int)ms));
    if (cr != 0) {
        JS_SetPropertyStr(ctx, result, "error",
                         JS_NewString(ctx, cr == -1 ? "timeout" : "unreachable"));
    }
    return result;
}

/* ------------------------------------------------------------------ */
/* Async (non-blocking) requests                                       */
/*                                                                     */
/* One persistent worker task does the blocking HTTP/TLS I/O; results  */
/* are handed back to the main loop through js_net_poll(), which runs  */
/* the JS callback on the QuickJS thread. QuickJS is single-threaded,  */
/* so the worker never touches a JSValue — it only owns the plain-C    */
/* request/result structs. While a request is in flight the UI loop,   */
/* timers and the freeze watchdog keep running.                        */
/* ------------------------------------------------------------------ */

#define NET_ASYNC_SLOTS 4
#define NET_ASYNC_STACK 10240
#define NET_ASYNC_PRIO  4

typedef struct {
    char *url;
    char *body;
    char *ct;
    char *path;
    int   timeout_ms;
    int   max_bytes;
    req_mode_t mode;
    JSValue cb;                 /* owned; only touched by the main loop */
    bool    has_cb;
    /* written by the worker under s_async_mux, read by js_net_poll */
    bool    done;
    net_result_t res;
} net_async_req_t;

static net_async_req_t *s_async_slots[NET_ASYNC_SLOTS];   /* main-loop only */
static SemaphoreHandle_t s_async_mux = NULL;
static QueueHandle_t s_async_q = NULL;
static bool s_async_started = false;

static void net_async_task(void *arg)
{
    (void)arg;
    for (;;) {
        net_async_req_t *r = NULL;
        if (xQueueReceive(s_async_q, &r, portMAX_DELAY) != pdTRUE || !r) continue;
        net_result_t res;
        net_perform(r->url, r->body ? "POST" : "GET", r->body, r->ct,
                    r->timeout_ms, r->mode, r->max_bytes, r->path, &res);
        xSemaphoreTake(s_async_mux, portMAX_DELAY);
        r->res = res;
        r->done = true;
        xSemaphoreGive(s_async_mux);
    }
}

static bool net_async_start(void)
{
    if (s_async_started) return true;
    if (!s_async_mux) s_async_mux = xSemaphoreCreateMutex();
    if (!s_async_q) s_async_q = xQueueCreate(NET_ASYNC_SLOTS, sizeof(net_async_req_t *));
    if (!s_async_mux || !s_async_q) return false;
    if (xTaskCreate(net_async_task, "net_async", NET_ASYNC_STACK, NULL,
                    NET_ASYNC_PRIO, NULL) != pdPASS) return false;
    s_async_started = true;
    return true;
}

static char *net_dup_str(const char *s)
{
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static void net_async_req_free(net_async_req_t *r)
{
    free(r->url);
    free(r->body);
    free(r->ct);
    free(r->path);
    free(r);
}

/* Shared submit helper for getAsync/postAsync/downloadAsync.
 * Returns a 1-based request handle, or throws. */
static JSValue net_async_submit(JSContext *ctx, const char *url, const char *body,
                                const char *ct, int timeout_ms, int max_bytes,
                                req_mode_t mode, const char *dest_path,
                                JSValueConst cb)
{
    if (!JS_IsFunction(ctx, cb))
        return JS_ThrowTypeError(ctx, "callback must be a function");
    if (!net_async_start())
        return JS_ThrowInternalError(ctx, "async worker unavailable");

    int slot = -1;
    for (int i = 0; i < NET_ASYNC_SLOTS; i++) {
        if (!s_async_slots[i]) { slot = i; break; }
    }
    if (slot < 0)
        return JS_ThrowRangeError(ctx, "too many in-flight net requests (max 4)");

    net_async_req_t *r = calloc(1, sizeof(*r));
    if (!r) return JS_ThrowOutOfMemory(ctx);
    r->url = net_dup_str(url);
    r->body = net_dup_str(body);
    r->ct = net_dup_str(ct);
    r->path = net_dup_str(dest_path);
    r->timeout_ms = timeout_ms;
    r->max_bytes = max_bytes;
    r->mode = mode;
    r->cb = JS_DupValue(ctx, cb);
    r->has_cb = true;
    if (!r->url || (body && !r->body) || (dest_path && !r->path)) {
        JS_FreeValue(ctx, r->cb);
        net_async_req_free(r);
        return JS_ThrowOutOfMemory(ctx);
    }

    s_async_slots[slot] = r;
    if (xQueueSend(s_async_q, &r, 0) != pdTRUE) {
        s_async_slots[slot] = NULL;
        JS_FreeValue(ctx, r->cb);
        net_async_req_free(r);
        return JS_ThrowInternalError(ctx, "async queue full");
    }
    return JS_NewInt32(ctx, slot + 1);   /* request handle (1-based) */
}

/* net.getAsync(url, cb, timeoutMs?, maxBytes?) -> handle */
static JSValue js_net_get_async(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 2) return JS_ThrowTypeError(ctx, "net.getAsync(url, cb, timeoutMs?, maxBytes?)");
    const char *url = JS_ToCString(ctx, argv[0]);
    if (!url) return JS_EXCEPTION;
    int timeout_ms = 30000;
    if (argc >= 3 && !JS_IsUndefined(argv[2])) JS_ToInt32(ctx, &timeout_ms, argv[2]);
    int max_bytes = BODY_CAP;
    if (argc >= 4 && !JS_IsUndefined(argv[3])) JS_ToInt32(ctx, &max_bytes, argv[3]);
    JSValue r = net_async_submit(ctx, url, NULL, NULL, timeout_ms, max_bytes,
                                 REQ_TEXT, NULL, argv[1]);
    JS_FreeCString(ctx, url);
    return r;
}

/* net.postAsync(url, body, cb, contentType?, timeoutMs?, maxBytes?) -> handle */
static JSValue js_net_post_async(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 3)
        return JS_ThrowTypeError(ctx, "net.postAsync(url, body, cb, contentType?, timeoutMs?, maxBytes?)");
    const char *url = JS_ToCString(ctx, argv[0]);
    const char *body = JS_ToCString(ctx, argv[1]);
    const char *ct = (argc >= 4 && !JS_IsUndefined(argv[3])) ? JS_ToCString(ctx, argv[3]) : NULL;
    int timeout_ms = 30000;
    if (argc >= 5 && !JS_IsUndefined(argv[4])) JS_ToInt32(ctx, &timeout_ms, argv[4]);
    int max_bytes = BODY_CAP;
    if (argc >= 6 && !JS_IsUndefined(argv[5])) JS_ToInt32(ctx, &max_bytes, argv[5]);
    JSValue r;
    if (!url || !body) {
        if (url) JS_FreeCString(ctx, url);
        if (body) JS_FreeCString(ctx, body);
        if (ct) JS_FreeCString(ctx, ct);
        return JS_EXCEPTION;
    }
    r = net_async_submit(ctx, url, body,
                         ct ? ct : "application/octet-stream",
                         timeout_ms, max_bytes, REQ_TEXT, NULL, argv[2]);
    if (ct) JS_FreeCString(ctx, ct);
    JS_FreeCString(ctx, url);
    JS_FreeCString(ctx, body);
    return r;
}

/* net.downloadAsync(url, path, cb, timeoutMs?, maxBytes?) -> handle */
static JSValue js_net_download_async(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 3)
        return JS_ThrowTypeError(ctx, "net.downloadAsync(url, path, cb, timeoutMs?, maxBytes?)");
    const char *url = JS_ToCString(ctx, argv[0]);
    const char *path = JS_ToCString(ctx, argv[1]);
    if (!url || !path) {
        if (url) JS_FreeCString(ctx, url);
        if (path) JS_FreeCString(ctx, path);
        return JS_EXCEPTION;
    }
    int timeout_ms = 30000;
    if (argc >= 4 && !JS_IsUndefined(argv[3])) JS_ToInt32(ctx, &timeout_ms, argv[3]);
    int max_bytes = BYTES_CAP_DEF;
    if (argc >= 5 && !JS_IsUndefined(argv[4])) JS_ToInt32(ctx, &max_bytes, argv[4]);
    JSValue r = net_async_submit(ctx, url, NULL, NULL, timeout_ms, max_bytes,
                                 REQ_FILE, path, argv[2]);
    JS_FreeCString(ctx, url);
    JS_FreeCString(ctx, path);
    return r;
}

/* Drain completed async requests and invoke their JS callbacks.
 * Called from app_loop() on the QuickJS/main task every frame. */
void js_net_poll(JSContext *ctx)
{
    if (!ctx || !s_async_started) return;
    for (int i = 0; i < NET_ASYNC_SLOTS; i++) {
        net_async_req_t *r = s_async_slots[i];
        if (!r) continue;
        bool done = false;
        xSemaphoreTake(s_async_mux, portMAX_DELAY);
        if (r->done) done = true;
        xSemaphoreGive(s_async_mux);
        if (!done) continue;

        s_async_slots[i] = NULL;              /* slot table is main-loop only */
        JSValue arg = net_result_to_js(ctx, &r->res, r->mode);
        net_result_free(&r->res);
        JSValue cb = r->cb;
        bool has_cb = r->has_cb;
        net_async_req_free(r);

        if (has_cb && JS_IsFunction(ctx, cb)) {
            JSValue ret = JS_Call(ctx, cb, JS_UNDEFINED, 1, &arg);
            if (JS_IsException(ret)) {
                JSValue e = JS_GetException(ctx);
                const char *s = JS_ToCString(ctx, e);
                ESP_LOGE(TAG, "async callback threw: %s", s ? s : "exception");
                if (s) JS_FreeCString(ctx, s);
                JS_FreeValue(ctx, e);
            }
            JS_FreeValue(ctx, ret);
        }
        JS_FreeValue(ctx, cb);
        JS_FreeValue(ctx, arg);
    }
}

void js_net_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("get",      3, js_net_get),
        JS_CFUNC_DEF("getBytes", 3, js_net_get_bytes),
        JS_CFUNC_DEF("download", 4, js_net_download),
        JS_CFUNC_DEF("post",     5, js_net_post),
        JS_CFUNC_DEF("getJSON",  2, js_net_get_json),
        JS_CFUNC_DEF("tcping",   3, js_net_tcping),
        JS_CFUNC_DEF("getAsync",      4, js_net_get_async),
        JS_CFUNC_DEF("postAsync",     6, js_net_post_async),
        JS_CFUNC_DEF("downloadAsync", 5, js_net_download_async),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "net", obj);
}
