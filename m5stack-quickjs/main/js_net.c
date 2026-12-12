/*
 * M5Stack QuickJS OS — network client helpers (see js_net.h)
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
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "lwip/netdb.h"

#include "js_net.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-net";

#define BODY_CAP 8192

/* Split "http://host[:port]/path" into parts. Returns false on garbage.
 * scheme must be http (https/TLS is not supported). */
static bool parse_url(const char *url, char *host, size_t hostsZ,
                      int *port, char *path, size_t pathsz)
{
    const char *p = url;
    if (!strncasecmp(p, "http://", 7)) p += 7;
    else if (!strncasecmp(p, "https://", 8)) {
        ESP_LOGE(TAG, "https not supported (no TLS)");
        return false;
    }
    const char *slash = strchr(p, '/');
    const char *colon = strchr(p, ':');
    const char *hostEnd = p + strlen(p);
    if (slash && (!colon || slash < colon)) hostEnd = slash;
    if (colon && (!slash || colon < slash)) hostEnd = colon;

    size_t hl = (size_t)(hostEnd - p);
    if (hl == 0 || hl >= hostsZ) return false;
    memcpy(host, p, hl);
    host[hl] = 0;

    *port = 80;
    if (colon && (!slash || colon < slash)) {
        *port = atoi(colon + 1);
        if (*port <= 0 || *port > 65535) return false;
    }
    snprintf(path, pathsz, "%s", slash ? slash : "/");
    return true;
}

/* Resolve host -> sockaddr_in (IPv4). */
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

/* net.get(url, timeoutMs?) -> {ok, status, body, ms, error} */
static JSValue js_net_get(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *url = JS_ToCString(ctx, argv[0]);
    if (!url) return JS_EXCEPTION;
    int timeout_ms = 5000;
    if (argc >= 2) JS_ToInt32(ctx, &timeout_ms, argv[1]);
    if (timeout_ms < 200) timeout_ms = 200;
    if (timeout_ms > 30000) timeout_ms = 30000;

    JSValue result = JS_NewObject(ctx);
    char host[64], path[128];
    int port = 80;

    if (!parse_url(url, host, sizeof(host), &port, path, sizeof(path))) {
        JS_FreeCString(ctx, url);
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error", JS_NewString(ctx, "bad url (http://host/path)"));
        return result;
    }

    struct sockaddr_in sa;
    if (!resolve(host, port, &sa)) {
        JS_FreeCString(ctx, url);
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error", JS_NewString(ctx, "DNS failed"));
        return result;
    }

    int64_t t0 = esp_timer_get_time();
    int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock < 0) {
        JS_FreeCString(ctx, url);
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error", JS_NewString(ctx, "socket() failed"));
        return result;
    }

    int cr = connect_timed(sock, &sa, timeout_ms);
    if (cr != 0) {
        close(sock);
        JS_FreeCString(ctx, url);
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error",
            JS_NewString(ctx, cr == -1 ? "connect timeout" : "connect failed"));
        return result;
    }

    /* Receive deadline = remaining budget. */
    struct timeval rv = { .tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &rv, sizeof(rv));

    char req[320];
    int rn = snprintf(req, sizeof(req),
        "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: M5OS/1.0\r\nAccept: */*\r\nConnection: close\r\n\r\n",
        path, host);
    if (rn <= 0 || (int)write(sock, req, (size_t)rn) != rn) {
        close(sock);
        JS_FreeCString(ctx, url);
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error", JS_NewString(ctx, "send failed"));
        return result;
    }

    char *buf = heap_caps_malloc(BODY_CAP + 512, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) buf = heap_caps_malloc(BODY_CAP + 512, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!buf) {
        close(sock);
        JS_FreeCString(ctx, url);
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error", JS_NewString(ctx, "OOM"));
        return result;
    }

    int total = 0, r;
    while (total < BODY_CAP && (r = recv(sock, buf + total, BODY_CAP - total, 0)) > 0) {
        total += r;
    }
    close(sock);
    int64_t ms = (esp_timer_get_time() - t0) / 1000;
    buf[total > 0 ? total : 0] = 0;

    JS_SetPropertyStr(ctx, result, "ms", JS_NewInt32(ctx, (int)ms));

    if (total < 12 || strncmp(buf, "HTTP/", 5) != 0) {
        heap_caps_free(buf);
        JS_FreeCString(ctx, url);
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error", JS_NewString(ctx, "no/bad HTTP response"));
        return result;
    }

    int status = atoi(buf + 9);
    char *hdrEnd = strstr(buf, "\r\n\r\n");
    int bodyOff = hdrEnd ? (int)(hdrEnd - buf) + 4 : total;
    if (bodyOff > total) bodyOff = total;

    JS_SetPropertyStr(ctx, result, "ok", JS_TRUE);
    JS_SetPropertyStr(ctx, result, "status", JS_NewInt32(ctx, status));
    JS_SetPropertyStr(ctx, result, "body", JS_NewStringLen(ctx, buf + bodyOff, (size_t)(total - bodyOff)));
    JS_SetPropertyStr(ctx, result, "bytes", JS_NewInt32(ctx, total - bodyOff));
    heap_caps_free(buf);
    JS_FreeCString(ctx, url);
    return result;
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
        JS_CFUNC_DEF("get",    2, js_net_get),
        JS_CFUNC_DEF("tcping", 3, js_net_tcping),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "net", obj);
}