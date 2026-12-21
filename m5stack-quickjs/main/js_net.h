/*
 * M5Stack QuickJS OS — network client helpers (js_net)
 *
 *   net.get(url, timeoutMs?)   -> {ok, status, body, ms, error}
 *       Plain HTTP/1.0 GET (http://host[:port]/path, default port 80).
 *       Body is capped at 8 KB. Blocking; needs Wi-Fi STA connected.
 *   net.tcping(host, port?, timeoutMs?) -> {ok, ms, error}
 *       TCP connect time in ms (a poor-man's ping; ICMP needs raw sockets).
 *
 * Implemented on raw lwip sockets (same approach as the SNTP client).
 */

#ifndef JS_NET_H
#define JS_NET_H

#include "quickjs.h"

void js_net_init(JSContext *ctx);

/* Async (non-blocking) API — the blocking HTTP/TLS work runs on a worker
 * task; js_net_poll() (called from app_loop on the main/QuickJS task) drains
 * completed requests and invokes the JS callback with the same result object
 * the sync calls return. The UI loop, timers and watchdog keep running.
 *   net.getAsync(url, cb, timeoutMs?, maxBytes?)                -> handle
 *   net.postAsync(url, body, cb, contentType?, timeoutMs?, maxBytes?) -> handle
 *   net.downloadAsync(url, path, cb, timeoutMs?, maxBytes?)     -> handle
 * cb(result) runs on the main loop; at most 4 requests in flight. */
void js_net_poll(JSContext *ctx);

#endif /* JS_NET_H */