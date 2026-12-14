/*
 * M5Stack QuickJS OS — Wi-Fi station + transfer AP (js_wifi)
 *
 * JS API:
 *   wifi.startScan()            kick off a scan (non-blocking)
 *   wifi.scanBusy()             -> bool
 *   wifi.scanResults()          -> [{ssid, rssi, auth, channel, bssid}, ...] or null
 *   wifi.connect(ssid, pass)    connect (non-blocking; watch status())
 *   wifi.disconnect()
 *   wifi.status()               -> {state, ssid, ip, rssi, channel}
 *                                state: "idle"|"connecting"|"connected"|"failed"
 *   wifi.ip()                   -> "192.168.x.x" or ""
 *   wifi.saveConfig(ssid, pass?, tz?)  -> bool  (writes /storage/wifi.json)
 *   wifi.loadConfig()           -> {ssid, tz, hasPass} | null
 *
 * C API (transfer module / boot sequence):
 *   js_wifi_transfer_start()    AP+STA bring-up + event handlers
 *   js_wifi_boot_connect()      auto-connect from /storage/wifi.json (async)
 *   js_wifi_connect_now(ssid, pass)
 *   js_wifi_load_config(ssid, sn, pass, pn, tz)  -> bool
 *   js_wifi_save_config(ssid, pass, tz)          -> bool
 *   js_wifi_sta_info(state, ip, ipsz, rssi)
 */

#ifndef JS_WIFI_H
#define JS_WIFI_H

#include <stdbool.h>
#include <stddef.h>
#include "quickjs.h"

void js_wifi_init(JSContext *ctx);

void js_wifi_transfer_start(void);
void js_wifi_boot_connect(void);
bool js_wifi_connect_now(const char *ssid, const char *pass);
bool js_wifi_load_config(char *ssid, size_t sn, char *pass, size_t pn, int *tz);
bool js_wifi_save_config(const char *ssid, const char *pass, int tz);
bool js_wifi_forget_config(void);
void js_wifi_sta_info(const char **state, char *ip, size_t ipsz, int *rssi);

/* Current STA IPv4 string ("" when disconnected). Used by js_mdns and the
 * web /api/sys endpoint. */
const char *js_wifi_get_ip(void);

#endif /* JS_WIFI_H */