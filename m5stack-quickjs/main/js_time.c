/*
 * M5Stack QuickJS OS — RTC + SNTP (see js_time.h)
 */

#include <string.h>
#include <stdio.h>
#include <time.h>
#include <sys/time.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "lwip/netdb.h"

#include "js_time.h"
#include "js_settings.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-time";

#define NTP_DEFAULT_SERVER   "pool.ntp.org"
#define NTP_PORT             123
#define NTP_TO_EPOCH_BIAS    2208988800u  /* 1900 -> 1970 in SECONDS */

/* Timezone: minutes east of UTC (e.g. Kolkata = +330). Applied manually
 * (gmtime + offset) so we don't depend on newlib's TZ-string parsing. */
static int s_tz_minutes = 0;

static void epoch_to_tm(time_t epoch, struct tm *out)
{
    time_t local = epoch + (time_t)s_tz_minutes * 60;
    gmtime_r(&local, out);
}

static void js_time_set_tz_minutes_impl(int min)
{
    if (min < -720) min = -720;
    if (min > 840) min = 840;          /* +14:00 */
    s_tz_minutes = min;
    int h = min / 60, m = min % 60;
    ESP_LOGI(TAG, "timezone set to UTC%+d:%02d (%d minutes)", h, m, min);
}

static JSValue tm_to_obj(JSContext *ctx, const struct tm *t, time_t epoch)
{
    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "epoch", JS_NewInt64(ctx, (int64_t)epoch));
    JS_SetPropertyStr(ctx, obj, "y",  JS_NewInt32(ctx, t->tm_year + 1900));
    JS_SetPropertyStr(ctx, obj, "mo", JS_NewInt32(ctx, t->tm_mon + 1));
    JS_SetPropertyStr(ctx, obj, "d",  JS_NewInt32(ctx, t->tm_mday));
    JS_SetPropertyStr(ctx, obj, "h",  JS_NewInt32(ctx, t->tm_hour));
    JS_SetPropertyStr(ctx, obj, "mi", JS_NewInt32(ctx, t->tm_min));
    JS_SetPropertyStr(ctx, obj, "s",  JS_NewInt32(ctx, t->tm_sec));
    JS_SetPropertyStr(ctx, obj, "wd", JS_NewInt32(ctx, t->tm_wday)); /* 0 = Sunday */
    return obj;
}

static JSValue js_time_now(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    time_t epoch = time(NULL);
    struct tm t;
    epoch_to_tm(epoch, &t);
    return tm_to_obj(ctx, &t, epoch);
}

static JSValue js_time_epoch(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewInt64(ctx, (int64_t)time(NULL));
}

/* Local-time struct tm -> UTC epoch seconds (portable; newlib here lacks
 * timegm). Howard Hinnant's "days from civil" algorithm. */
static time_t tm_to_epoch_utc(const struct tm *t)
{
    int64_t y = t->tm_year + 1900;
    int64_t m = t->tm_mon + 1;
    y -= (m <= 2);
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + t->tm_mday - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = era * 146097 + doe - 719468;
    return (time_t)(days * 86400 + t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec);
}

static JSValue js_time_set(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int y, mo, d, h, mi, s;
    if (argc < 6 ||
        JS_ToInt32(ctx, &y, argv[0]) || JS_ToInt32(ctx, &mo, argv[1]) ||
        JS_ToInt32(ctx, &d, argv[2])  || JS_ToInt32(ctx, &h, argv[3]) ||
        JS_ToInt32(ctx, &mi, argv[4]) || JS_ToInt32(ctx, &s, argv[5]))
        return JS_ThrowTypeError(ctx, "time.set(y, mo, d, h, mi, s)");

    struct tm t;
    memset(&t, 0, sizeof(t));
    t.tm_year = y - 1900;
    t.tm_mon  = mo - 1;
    t.tm_mday = d;
    t.tm_hour = h;
    t.tm_min  = mi;
    t.tm_sec  = s;
    t.tm_isdst = -1;

    time_t epoch = tm_to_epoch_utc(&t);   /* input is local time... */
    epoch -= (time_t)s_tz_minutes * 60;   /* ...convert to UTC epoch */

    struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
    if (settimeofday(&tv, NULL) != 0) {
        ESP_LOGE(TAG, "settimeofday failed");
        return JS_FALSE;
    }
    ESP_LOGI(TAG, "clock set manually: %04d-%02d-%02d %02d:%02d:%02d (epoch %lld)",
             y, mo, d, h, mi, s, (long long)epoch);
    return JS_TRUE;
}

void js_time_set_tz_minutes(int min)
{
    js_time_set_tz_minutes_impl(min);
}

/* time.tz() -> current offset in MINUTES east of UTC;
 * time.tz(minutes) -> set it (e.g. time.tz(330) = Asia/Kolkata). */
static JSValue js_time_tz(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_NewInt32(ctx, s_tz_minutes);
    int off;
    if (JS_ToInt32(ctx, &off, argv[0]) || off < -720 || off > 840)
        return JS_ThrowTypeError(ctx, "time.tz(minutes -720..840), e.g. 330 = UTC+5:30");
    js_time_set_tz_minutes_impl(off);
    return JS_TRUE;
}

/* NTP exchange core (no JS): resolve server, query, validate, set clock.
 * Returns true and fills *out_epoch on success. Shared by time.sync()
 * and the boot-time auto-sync. */
bool js_time_sync_core(const char *server, int timeout_ms, time_t *out_epoch)
{
    if (!server) server = NTP_DEFAULT_SERVER;
    if (timeout_ms < 200) timeout_ms = 200;
    if (timeout_ms > 15000) timeout_ms = 15000;

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(TAG, "ntp socket() failed");
        return false;
    }

    struct timeval tv = {
        .tv_sec  = timeout_ms / 1000,
        .tv_usec = (timeout_ms % 1000) * 1000,
    };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    /* Resolve the server name (or accept a literal IP). */
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(NTP_PORT);

    struct hostent *he = gethostbyname(server);
    if (he && he->h_addrtype == AF_INET && he->h_addr_list[0]) {
        memcpy(&sa.sin_addr, he->h_addr_list[0], sizeof(sa.sin_addr));
    } else {
        u32_t ip = inet_addr(server);
        if (ip == INADDR_NONE) {
            ESP_LOGE(TAG, "ntp DNS lookup failed: %s", server);
            closesocket(sock);
            return false;
        }
        sa.sin_addr.s_addr = ip;
    }

    /* Build the client request: LI=0, VN=4, mode=3, orig-tx = now. */
    uint8_t req[48];
    memset(req, 0, sizeof(req));
    req[0] = 0x23;
    time_t now = time(NULL);
    uint64_t now_ntp = (uint64_t)now + NTP_TO_EPOCH_BIAS;
    for (int i = 0; i < 8; i++) {
        req[40 + i] = (uint8_t)(now_ntp >> (56 - 8 * i));
    }

    if (sendto(sock, req, sizeof(req), 0,
               (struct sockaddr *)&sa, sizeof(sa)) != (int)sizeof(req)) {
        ESP_LOGE(TAG, "ntp sendto failed");
        closesocket(sock);
        return false;
    }

    uint8_t resp[48];
    int n = recv(sock, resp, sizeof(resp), 0);
    closesocket(sock);

    if (n != (int)sizeof(resp)) {
        ESP_LOGW(TAG, "ntp: timeout / no response (n=%d)", n);
        return false;
    }
    if ((resp[0] & 0x07) != 0x04) {   /* mode must be 4 (server) */
        ESP_LOGW(TAG, "ntp: bad mode");
        return false;
    }

    /* Transmit timestamp = bytes 40..47: the UPPER 32 bits are whole seconds
     * since 1900; the lower 32 bits are the fraction. Using the full 64-bit
     * value (or subtracting the bias from it) yields garbage — seconds only! */
    uint32_t secs = ((uint32_t)resp[40] << 24) | ((uint32_t)resp[41] << 16) |
                    ((uint32_t)resp[42] << 8) | (uint32_t)resp[43];
    /* Sanity range 2020..2100 — compare in 64-bit (bias+2100 overflows u32!) */
    uint64_t secs64 = secs;
    if (secs64 < (uint64_t)NTP_TO_EPOCH_BIAS + 1577836800ULL ||   /* < 2020 */
        secs64 > (uint64_t)NTP_TO_EPOCH_BIAS + 4102444800ULL) {   /* > 2100 */
        ESP_LOGE(TAG, "NTP bad timestamp: %02X %02X %02X %02X (secs=%u)",
                 resp[40], resp[41], resp[42], resp[43], (unsigned)secs);
        return false;
    }
    time_t epoch = (time_t)(secs - NTP_TO_EPOCH_BIAS);

    struct timeval stv = { .tv_sec = epoch, .tv_usec = 0 };
    settimeofday(&stv, NULL);

    struct tm t;
    epoch_to_tm(epoch, &t);
    ESP_LOGI(TAG, "NTP sync OK: %04d-%02d-%02d %02d:%02d:%02d",
             t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    if (out_epoch) *out_epoch = epoch;
    return true;
}

/* time.sync(server?, timeoutMs?) -> {ok, epoch, error} */
static JSValue js_time_sync(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char server_buf[64];
    const char *server = NTP_DEFAULT_SERVER;
    if (argc >= 1 && !JS_IsUndefined(argv[0]) && !JS_IsNull(argv[0])) {
        const char *s = JS_ToCString(ctx, argv[0]);
        if (s) {
            snprintf(server_buf, sizeof(server_buf), "%s", s);
            JS_FreeCString(ctx, s);
            server = server_buf;
        }
    }
    int timeout_ms = 3000;
    if (argc >= 2) JS_ToInt32(ctx, &timeout_ms, argv[1]);

    JSValue result = JS_NewObject(ctx);
    time_t epoch = 0;
    if (js_time_sync_core(server, timeout_ms, &epoch)) {
        JS_SetPropertyStr(ctx, result, "ok", JS_TRUE);
        JS_SetPropertyStr(ctx, result, "epoch", JS_NewInt64(ctx, (int64_t)epoch));
    } else {
        JS_SetPropertyStr(ctx, result, "ok", JS_FALSE);
        JS_SetPropertyStr(ctx, result, "error",
                         JS_NewString(ctx, "sync failed (details on serial)"));
    }
    return result;
}

/* ------------------------------------------------------------------ */
/* Auto-sync — called from the Wi-Fi GOT_IP event handler.              */
/* Runs in a one-shot task (the NTP exchange blocks up to ~5 s and must */
/* not stall the event task or the JS loop). Gated by settings.autoNtp. */
/* Syncs when the clock is unset (< 2023) or the last auto-sync is      */
/* older than 6 h. A manually-set clock is left alone until it ages.    */
/* ------------------------------------------------------------------ */

static volatile bool s_auto_running = false;
static time_t s_last_auto_sync = 0;

#define AUTO_RESYNC_SEC (6 * 3600)

static void ntp_auto_task(void *arg)
{
    s_auto_running = true;
    /* Copy the server string — settings can change under a running task. */
    char server_buf[64];
    snprintf(server_buf, sizeof(server_buf), "%s",
             js_settings_get_str("ntpServer", NTP_DEFAULT_SERVER));

    time_t epoch = 0;
    bool ok = false;
    /* Retry with backoff: the first attempt fires right after GOT_IP and can
     * race newly-initialized DNS/routing; recover without waiting for reconnect. */
    static const int delays_ms[] = { 0, 3000, 8000, 20000 };
    for (int attempt = 0; attempt < 4 && !ok; attempt++) {
        if (delays_ms[attempt] > 0) vTaskDelay(pdMS_TO_TICKS(delays_ms[attempt]));
        ESP_LOGI(TAG, "auto-NTP attempt %d/4 (%s)", attempt + 1, server_buf);
        ok = js_time_sync_core(server_buf, 6000, &epoch);
    }
    if (ok) {
        s_last_auto_sync = epoch;
    } else {
        ESP_LOGW(TAG, "auto-NTP failed after 4 attempts — retries on next reconnect");
    }
    s_auto_running = false;
    vTaskDelete(NULL);
}

void js_time_auto_sync(void)
{
    if (s_auto_running) return;
    if (!js_settings_get_bool("autoNtp", true)) return;
    time_t now = time(NULL);
    bool unsynced = now < 1700000000;   /* ~Nov 2023: no RTC battery -> always after boot */
    bool stale = s_last_auto_sync != 0 && (now - s_last_auto_sync > AUTO_RESYNC_SEC);
    if (!unsynced && !stale) return;
    ESP_LOGI(TAG, "auto-NTP: clock %s — syncing", unsynced ? "unset" : "stale (>6h)");
    if (xTaskCreate(ntp_auto_task, "ntp-auto", 6144, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "auto-NTP task OOM");
    }
}

void js_time_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("now",   0, js_time_now),
        JS_CFUNC_DEF("epoch", 0, js_time_epoch),
        JS_CFUNC_DEF("set",   6, js_time_set),
        JS_CFUNC_DEF("tz",    1, js_time_tz),
        JS_CFUNC_DEF("sync",  2, js_time_sync),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "time", obj);
}