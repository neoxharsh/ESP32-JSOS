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

#endif /* JS_NET_H */