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

#include "js_net.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-net";

#define BODY_CAP 16384          /* max response body bytes */
#define TIMEOUT_DEF 5000
#define TIMEOUT_MAX 20000       /* keep under the 45 s freeze watchdog */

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
} http_buf_t;

static esp_err_t http_ev_cb(esp_http_client_event_t *evt)
{
    http_buf_t *hb = (http_buf_t *)evt->user_data;
    if (!hb || !hb->buf) return ESP_OK;

    if (evt->event_id == HTTP_EVENT_REDIRECT) {
        hb->len = 0;
        hb->buf[0] = '\0';
    } else if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data && evt->data_len > 0) {
        int avail = hb->cap - hb->len;
        if (avail > 0) {
            int n = evt->data_len < avail ? evt->data_len : avail;
            memcpy(hb->buf + hb->len, evt->data, (size_t)n);
            hb->len += n;
            hb->buf[hb->len] = '\0';
        }
    }
    return ESP_OK;
}

/* http_req(ctx, url, method|"GET", body, contentType, timeoutMs)
 * -> {ok, status, body, bytes, ms, error?} */
static JSValue http_req(JSContext *ctx, const char *url, const char *method,
                        const char *body, const char *contentType, int timeout_ms)
{
    JSValue result = JS_NewObject(ctx);
    int64_t t0 = esp_timer_get_time();

    if (!url || (strncasecmp(url, "http://", 7) && strncasecmp(url, "https://", 8))) {
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error", JS_NewString(ctx, "bad url (need http:// or https://)"));
        return result;
    }
    if (timeout_ms < 200) timeout_ms = 200;
    if (timeout_ms > TIMEOUT_MAX) timeout_ms = TIMEOUT_MAX;

    char *buf = heap_caps_malloc(BODY_CAP + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) buf = heap_caps_malloc(BODY_CAP + 1, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!buf) {
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error", JS_NewString(ctx, "oom"));
        return result;
    }
    buf[0] = '\0';
    http_buf_t hb = { .buf = buf, .len = 0, .cap = BODY_CAP };

    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = timeout_ms,
        .user_agent = "M5OS/1.1",
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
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
        heap_caps_free(buf);
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error", JS_NewString(ctx, "client init failed (OOM?)"));
        return result;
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

    JS_SetPropertyStr(ctx, result, "ms", JS_NewInt32(ctx, (int)ms));

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "http_req %s failed: %s", url, esp_err_to_name(err));
        heap_caps_free(buf);
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error",
                         JS_NewString(ctx, esp_err_to_name(err)));
        return result;
    }

    JS_SetPropertyStr(ctx, result, "ok", JS_TRUE);
    JS_SetPropertyStr(ctx, result, "status", JS_NewInt32(ctx, status));
    JS_SetPropertyStr(ctx, result, "body", JS_NewStringLen(ctx, buf, (size_t)hb.len));
    JS_SetPropertyStr(ctx, result, "bytes", JS_NewInt32(ctx, hb.len));
    heap_caps_free(buf);
    return result;
}

/* net.get(url, timeoutMs?) -> {ok, status, body, bytes, ms, error} */
static JSValue js_net_get(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *url = JS_ToCString(ctx, argv[0]);
    if (!url) return JS_EXCEPTION;
    int timeout_ms = TIMEOUT_DEF;
    if (argc >= 2) JS_ToInt32(ctx, &timeout_ms, argv[1]);
    JSValue r = http_req(ctx, url, "GET", NULL, NULL, timeout_ms);
    JS_FreeCString(ctx, url);
    return r;
}

/* net.post(url, body, contentType?, timeoutMs?) -> {ok, status, body, bytes, ms, error} */
static JSValue js_net_post(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 2) return JS_ThrowTypeError(ctx, "net.post(url, body, contentType?, timeoutMs?)");
    const char *url = JS_ToCString(ctx, argv[0]);
    const char *body = JS_ToCString(ctx, argv[1]);
    if (!url || !body) {
        JS_FreeCString(ctx, url); JS_FreeCString(ctx, body);
        return JS_EXCEPTION;
    }
    const char *ct = (argc >= 3) ? JS_ToCString(ctx, argv[2]) : NULL;
    int timeout_ms = TIMEOUT_DEF;
    if (argc >= 4) JS_ToInt32(ctx, &timeout_ms, argv[3]);
    JSValue r = http_req(ctx, url, "POST", body, ct ? ct : "application/octet-stream", timeout_ms);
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
    if (argc >= 2) JS_ToInt32(ctx, &timeout_ms, argv[1]);

    JSValue r = http_req(ctx, url, "GET", NULL, NULL, timeout_ms);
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

void js_net_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("get",     2, js_net_get),
        JS_CFUNC_DEF("post",    4, js_net_post),
        JS_CFUNC_DEF("getJSON", 2, js_net_get_json),
        JS_CFUNC_DEF("tcping",  3, js_net_tcping),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "net", obj);
}
