/*
 * M5Stack QuickJS OS — Real-time clock + SNTP time sync (js_time)
 *
 * The Fire has no battery-backed RTC, so the clock starts at 0 on every
 * boot. Two ways to set it:
 *
 *   time.sync(server?, timeoutMs?)  -> {ok, epoch, error}
 *       Blocking SNTP query (default server "pool.ntp.org", default
 *       timeout 3000 ms). Requires Wi-Fi STA to be connected.
 *   time.set(y, mo, d, h, mi, s)    -> bool
 *       Set the clock manually (components interpreted in the current
 *       timezone; see time.tz).
 *
 *   time.now()          -> {epoch, y, mo, d, h, mi, s, wd}  (wd: 0=Sun)
 *   time.epoch()        -> current Unix timestamp (seconds)
 *   time.tz(offsetHours)-> set timezone offset (e.g. 9 for JST), returns bool
 *
 * Implementation: minimal SNTP client over a raw lwip UDP socket (no
 * dependency on the esp_netif_sntp component).
 */

#ifndef JS_TIME_H
#define JS_TIME_H

#include <stdbool.h>
#include <time.h>
#include "quickjs.h"

void js_time_init(JSContext *ctx);

/* Set the timezone offset in MINUTES east of UTC (e.g. 330 = Asia/Kolkata,
 * UTC+5:30). Used by time.tz() and by the boot Wi-Fi connect (tz field of
 * /storage/wifi.json). */
void js_time_set_tz_minutes(int min);

/* NTP exchange without JS (used by time.sync and the auto-sync task).
 * Returns true and fills *out_epoch on success. */
bool js_time_sync_core(const char *server, int timeout_ms, time_t *out_epoch);

/* Boot-time auto-sync: called from the Wi-Fi GOT_IP handler. Spawns a
 * one-shot task when settings.autoNtp is on and the clock is unset (>6 h
 * stale re-syncs). Non-blocking. */
void js_time_auto_sync(void);

#endif /* JS_TIME_H */