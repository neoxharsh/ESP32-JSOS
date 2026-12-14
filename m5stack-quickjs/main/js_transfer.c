/*
 * M5Stack QuickJS OS — file transfer & web file manager (js_transfer)
 *
 * Three interfaces onto /storage:
 *   1. Serial PUT protocol (line-based, used by the dev tooling):
 *        PUT <name> <size>\n  ...wait 0.6s...  <body>   -> "OK\n"/"ERR\n"
 *   2. Legacy web upload:  POST /upload?name=<file>   (body = bytes)
 *   3. Web file manager (see web_ui.h) + JSON API:
 *        GET  /api/list?path=<rel>            -> {entries:[{name,size,dir}]}
 *        POST /api/upload?path=<dir>&name=<relname>  (body = bytes;
 *             name may contain subfolders — folders are created)
 *        POST /api/delete?path=<rel>          -> {ok}
 *        GET  /api/wifi                       -> {ok, ssid, tz, hasPass}
 *        POST /api/wifi  {ssid,pass?,tz?,connect?} -> writes wifi.json
 *        POST /api/wifi/forget                -> removes wifi.json
 *        GET  /api/status                     -> {sta, ip, rssi, ssid, tz}
 *        POST /api/reboot                     -> resp, then esp_restart()
 *
 * <rel> paths are relative to /storage ("" = root). Path traversal is
 * rejected everywhere.
 *
 * The transfer AP (WIFI_MODE_APSTA) keeps running; the STA side is managed
 * by the js_wifi module (which also auto-connects at boot from
 * /storage/wifi.json — see js_wifi_boot_connect).
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <unistd.h>
#include <errno.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "cJSON.h"

#include "esp_http_server.h"
#include "js_app_loader.h"
#include "js_transfer.h"
#include "js_wifi.h"
#include "js_settings.h"
#include "js_logbuf.h"
#include "js_ota.h"
#include "js_service.h"
#include "js_temp.h"
#include "js_neopixel.h"
#include "js_audio.h"
#include "js_repl.h"
#include "js_display.h"
#include "web_ui.h"

static const char *TAG = "js-transfer";
static SemaphoreHandle_t g_file_lock;

static void url_decode(char *s)
{
    char *r = s, *w = s;
    while (*r) {
        if (*r == '%' && isxdigit((unsigned char)r[1]) && isxdigit((unsigned char)r[2])) {
            char hex[3] = { r[1], r[2], 0 };
            *w++ = (char)strtol(hex, NULL, 16);
            r += 3;
        } else if (*r == '+') {
            *w++ = ' ';
            r++;
        } else {
            *w++ = *r++;
        }
    }
    *w = 0;
}

static esp_err_t query_val(const char *query, const char *key, char *out, size_t outlen)
{
    esp_err_t err = httpd_query_key_value(query, key, out, outlen);
    if (err == ESP_OK) url_decode(out);
    return err;
}

/* ------------------------------------------------------------------ */
/* Path validation (everything lives under /storage)                   */
/* ------------------------------------------------------------------ */

/* One path component: 1..64 chars, printable, no '/' and not "." or "..". */
static bool comp_ok(const char *s, size_t len)
{
    if (len == 0 || len > 64) return false;
    if (len == 1 && s[0] == '.') return false;
    if (len == 2 && s[0] == '.' && s[1] == '.') return false;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if ((unsigned char)c < 0x20 || (unsigned char)c == 0x7F) return false;
        if (c == '/') return false;
    }
    return true;
}

/* Whole relative path: components separated by '/', no leading/trailing
 * slash, no empty components. Empty string is allowed (means /storage root)
 * only when `allow_empty` is set. */
static bool relpath_ok(const char *p, bool allow_empty)
{
    if (!p) return false;
    if (!*p) return allow_empty;
    if (p[0] == '/') return false;
    size_t n = strlen(p);
    if (p[n - 1] == '/') return false;
    const char *start = p;
    while (start < p + n) {
        const char *slash = strchr(start, '/');
        size_t len = slash ? (size_t)(slash - start) : (n - (start - p));
        if (!comp_ok(start, len)) return false;
        if (!slash) break;
        start = slash + 1;
    }
    return true;
}

/* "/storage/<rel>" into out. rel must pass relpath_ok. */
static bool storage_path(const char *rel, char *out, size_t outlen)
{
    if (rel && !*rel) {
        snprintf(out, outlen, "/storage");
    } else {
        snprintf(out, outlen, "/storage/%s", rel ? rel : "");
    }
    return true;
}

static int safe_name(const char *name) {
    if (!name || !name[0] || name[0] == '/' || strchr(name, '\\')) return 0;
    const char *p = name;
    while ((p = strstr(p, "..")) != NULL) {
        if ((p == name || p[-1] == '/') && (p[2] == 0 || p[2] == '/')) return 0;
        p += 2;
    }
    return 1;
}

/* Legacy single-name upload (used by the old /upload endpoint). */
static FILE *open_upload_file(const char *name) {
    if (!safe_name(name) || !js_storage_is_ready()) return NULL;
    char path[96];
    snprintf(path, sizeof(path), "/storage/%s", name);
    for (char *p = path + strlen("/storage/"); *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(path, 0755);
            *p = '/';
        }
    }
    return fopen(path, "wb");
}

/* New upload: rel may contain subfolders (folder uploads); they are created. */
static FILE *open_upload_rel(const char *rel) {
    if (!relpath_ok(rel, false) || !js_storage_is_ready()) return NULL;
    char path[192];
    storage_path(rel, path, sizeof(path));
    for (char *p = path + strlen("/storage/"); *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(path, 0755);
            *p = '/';
        }
    }
    return fopen(path, "wb");
}

static esp_err_t upload_body(httpd_req_t *req, FILE *file) {
    static char buffer[1024];   /* callers hold g_file_lock */
    int remaining = req->content_len;
    while (remaining > 0) {
        int want = remaining > (int)sizeof(buffer) ? sizeof(buffer) : remaining;
        int received = httpd_req_recv(req, buffer, want);
        if (received <= 0 || fwrite(buffer, 1, received, file) != (size_t)received) {
            fclose(file); return ESP_FAIL;
        }
        remaining -= received;
    }
    fclose(file);
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* JSON helpers                                                        */
/* ------------------------------------------------------------------ */

static void json_escape_into(const char *s, char *out, size_t outlen)
{
    size_t o = 0;
    if (outlen < 8) { if (outlen) out[0] = 0; return; }
    for (; *s && o + 8 < outlen; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = (char)c; }
        else if (c == '\n')        { out[o++] = '\\'; out[o++] = 'n'; }
        else if (c == '\r')        { out[o++] = '\\'; out[o++] = 'r'; }
        else if (c == '\t')        { out[o++] = '\\'; out[o++] = 't'; }
        else if (c < 0x20)         { o += (size_t)snprintf(out + o, outlen - o, "\\u%04x", c); }
        else                       { out[o++] = (char)c; }
    }
    out[o] = 0;
}

static void send_json(httpd_req_t *req, const char *json)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

/* ------------------------------------------------------------------ */
/* API handlers                                                        */
/* ------------------------------------------------------------------ */

static esp_err_t api_list(httpd_req_t *req)
{
    char query[160] = {0}, rel[128] = {0};
    httpd_req_get_url_query_str(req, query, sizeof(query));
    query_val(query, "path", rel, sizeof(rel));

    if (!relpath_ok(rel, true)) {
        send_json(req, "{\"error\":\"bad path\"}");
        return ESP_OK;
    }
    char dir[192];
    storage_path(rel, dir, sizeof(dir));

    xSemaphoreTake(g_file_lock, portMAX_DELAY);
    DIR *dp = opendir(dir);
    if (!dp) {
        xSemaphoreGive(g_file_lock);
        send_json(req, "{\"error\":\"cannot open dir\"}");
        return ESP_OK;
    }

    /* Collect, then sort: directories first, then name (case-insensitive). */
    #define MAX_ENTRIES 64
    static struct { char name[65]; long size; bool dir; } ents[MAX_ENTRIES];
    int n = 0;
    struct dirent *de;
    while ((de = readdir(dp)) != NULL && n < MAX_ENTRIES) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        size_t nl = strlen(de->d_name);
        if (nl == 0 || nl >= 64) continue;
        struct stat st;
        memset(&st, 0, sizeof(st));          /* stat failure => size 0, not garbage */
        char nm[65], full[272];
        memcpy(nm, de->d_name, nl);
        nm[nl] = 0;
        snprintf(full, sizeof(full), "%s/%s", dir, nm);
        bool isdir = (stat(full, &st) == 0) && S_ISDIR(st.st_mode);
        strcpy(ents[n].name, nm);
        ents[n].size = isdir ? 0 : (long)st.st_size;
        ents[n].dir = isdir;
        n++;
    }
    closedir(dp);
    xSemaphoreGive(g_file_lock);

    for (int i = 1; i < n; i++) {           /* insertion sort */
        typeof(ents[0]) key = ents[i];
        int j = i - 1;
        while (j >= 0 &&
               (ents[j].dir != key.dir ||
                strcasecmp(ents[j].name, key.name) > 0)) {
            ents[j + 1] = ents[j];
            j--;
        }
        ents[j + 1] = key;
    }

    /* Build JSON in a heap buffer with STRICT clamping: snprintf returns the
     * length it WOULD have written, so never accumulate past the capacity. */
    size_t cap = 512 + (size_t)n * 288;
    char *out = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!out) out = heap_caps_malloc(cap, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!out) {
        send_json(req, "{\"error\":\"oom\"}");
        return ESP_OK;
    }
    int o = snprintf(out, cap, "{\"entries\":[");
    for (int i = 0; i < n; i++) {
        char esc[160];
        json_escape_into(ents[i].name, esc, sizeof(esc));
        int w = snprintf(out + o, cap - (size_t)o, "%s{\"name\":\"%s\",\"size\":%ld,\"dir\":%s}",
                         i ? "," : "", esc, ents[i].size, ents[i].dir ? "true" : "false");
        if (w < 0 || (size_t)(o + w) >= cap) break;   /* wouldn't fit — stop */
        o += w;
    }
    if ((size_t)o + 4 < cap) snprintf(out + o, cap - (size_t)o, "]}");
    else out[cap - 1] = 0;                             /* truncated — stay safe */
    send_json(req, out);
    heap_caps_free(out);
    return ESP_OK;
}

static esp_err_t api_upload(httpd_req_t *req)
{
    char query[256] = {0}, dir[128] = {0}, name[160] = {0};
    httpd_req_get_url_query_str(req, query, sizeof(query));
    query_val(query, "path", dir, sizeof(dir));
    query_val(query, "name", name, sizeof(name));

    if (!relpath_ok(dir, true) || !relpath_ok(name, false)) {
        send_json(req, "{\"ok\":false,\"error\":\"bad path\"}");
        return ESP_OK;
    }
    char rel[288];
    snprintf(rel, sizeof(rel), "%s%s%s", dir, dir[0] ? "/" : "", name);

    xSemaphoreTake(g_file_lock, portMAX_DELAY);
    FILE *f = open_upload_rel(rel);
    if (!f) {
        xSemaphoreGive(g_file_lock);
        send_json(req, "{\"ok\":false,\"error\":\"open failed\"}");
        return ESP_OK;
    }
    esp_err_t err = upload_body(req, f);
    xSemaphoreGive(g_file_lock);

    ESP_LOGI(TAG, "web upload %s (%d bytes) %s", rel, req->content_len,
             err == ESP_OK ? "ok" : "FAILED");
    char out[128];
    snprintf(out, sizeof(out), "{\"ok\":%s,\"size\":%d}", err == ESP_OK ? "true" : "false",
             req->content_len);
    send_json(req, out);
    return ESP_OK;
}

static esp_err_t api_delete(httpd_req_t *req)
{
    char query[192] = {0}, rel[128] = {0};
    httpd_req_get_url_query_str(req, query, sizeof(query));
    query_val(query, "path", rel, sizeof(rel));

    if (!relpath_ok(rel, false)) {
        send_json(req, "{\"ok\":false,\"error\":\"bad path\"}");
        return ESP_OK;
    }
    char full[192];
    storage_path(rel, full, sizeof(full));

    xSemaphoreTake(g_file_lock, portMAX_DELAY);
    struct stat st;
    int rc = (stat(full, &st) == 0)
             ? (S_ISDIR(st.st_mode) ? rmdir(full) : unlink(full))
             : -1;
    xSemaphoreGive(g_file_lock);

    ESP_LOGI(TAG, "delete %s -> %s", rel, rc == 0 ? "ok" : "failed");
    send_json(req, rc == 0 ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"delete failed\"}");
    return ESP_OK;
}

static esp_err_t api_wifi_get(httpd_req_t *req)
{
    char ssid[33] = {0}, pass[65] = {0};
    int tz = 0;
    bool have = js_wifi_load_config(ssid, sizeof(ssid), pass, sizeof(pass), &tz);

    char out[256];
    if (have) {
        char esc[72];
        json_escape_into(ssid, esc, sizeof(esc));
        snprintf(out, sizeof(out),
                 "{\"ok\":true,\"ssid\":\"%s\",\"tz\":%d,\"hasPass\":%s}",
                 esc, tz, pass[0] ? "true" : "false");
    } else {
        snprintf(out, sizeof(out), "{\"ok\":false,\"ssid\":\"\",\"tz\":0,\"hasPass\":false}");
    }
    send_json(req, out);
    return ESP_OK;
}

static esp_err_t api_wifi_post(httpd_req_t *req)
{
    char buf[320];
    int remaining = req->content_len;
    if (remaining <= 0 || remaining > (int)sizeof(buf) - 1) {
        send_json(req, "{\"ok\":false,\"error\":\"bad body\"}");
        return ESP_OK;
    }
    int received = httpd_req_recv(req, buf, remaining);
    if (received <= 0) {
        send_json(req, "{\"ok\":false,\"error\":\"recv failed\"}");
        return ESP_OK;
    }
    buf[received] = 0;

    cJSON *j = cJSON_Parse(buf);
    if (!j) {
        send_json(req, "{\"ok\":false,\"error\":\"bad json\"}");
        return ESP_OK;
    }
    const cJSON *js_ssid = cJSON_GetObjectItemCaseSensitive(j, "ssid");
    const cJSON *js_pass = cJSON_GetObjectItemCaseSensitive(j, "pass");
    const cJSON *js_tz   = cJSON_GetObjectItemCaseSensitive(j, "tz");
    const cJSON *js_conn = cJSON_GetObjectItemCaseSensitive(j, "connect");

    char ssid[33] = {0}, pass[65] = {0};
    int tz = 0;
    if (cJSON_IsString(js_ssid)) {
        snprintf(ssid, sizeof(ssid), "%s", js_ssid->valuestring);
    }
    if (cJSON_IsString(js_pass)) {
        snprintf(pass, sizeof(pass), "%s", js_pass->valuestring);
    }
    if (cJSON_IsNumber(js_tz)) {
        tz = js_tz->valueint;
        if (tz < -720) tz = -720;
        if (tz > 840) tz = 840;     /* minutes east of UTC (330 = UTC+5:30) */
    }
    bool connect_now = cJSON_IsTrue(js_conn);
    bool has_connect_key = (js_conn != NULL);
    cJSON_Delete(j);

    if (!ssid[0]) {
        send_json(req, "{\"ok\":false,\"error\":\"ssid required\"}");
        return ESP_OK;
    }

    /* No password given: keep the previously stored one (if any). */
    if (!pass[0]) {
        char old_ssid[33] = {0}, old_pass[65] = {0};
        int old_tz = 0;
        if (js_wifi_load_config(old_ssid, sizeof(old_ssid), old_pass, sizeof(old_pass), &old_tz)) {
            strcpy(pass, old_pass);
        }
    }

    xSemaphoreTake(g_file_lock, portMAX_DELAY);
    bool ok = js_wifi_save_config(ssid, pass, tz);
    xSemaphoreGive(g_file_lock);

    if (ok && has_connect_key && connect_now) {
        js_wifi_connect_now(ssid, pass[0] ? pass : NULL);
    }
    ESP_LOGI(TAG, "wifi config saved (ssid='%s', tz=%d, connect=%d)", ssid, tz,
             ok && has_connect_key && connect_now);
    send_json(req, ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"save failed\"}");
    return ESP_OK;
}

static esp_err_t api_wifi_forget(httpd_req_t *req)
{
    xSemaphoreTake(g_file_lock, portMAX_DELAY);
    bool ok = js_wifi_forget_config();
    xSemaphoreGive(g_file_lock);
    send_json(req, ok ? "{\"ok\":true}" : "{\"ok\":false}");
    return ESP_OK;
}

static esp_err_t api_status(httpd_req_t *req)
{
    const char *state = "?";
    char ip[16] = {0};
    int rssi = 0;
    js_wifi_sta_info(&state, ip, sizeof(ip), &rssi);

    char ssid[33] = {0}, pass[65] = {0};
    int tz = 0;
    bool have = js_wifi_load_config(ssid, sizeof(ssid), pass, sizeof(pass), &tz);

    char esc[72];
    json_escape_into(ssid, esc, sizeof(esc));
    char out[320];
    snprintf(out, sizeof(out),
             "{\"sta\":\"%s\",\"ip\":\"%s\",\"rssi\":%d,\"ssid\":\"%s\",\"tz\":%d,\"saved\":%s}",
             state, ip, rssi, have ? esc : "", have ? tz : 0, have ? "true" : "false");
    send_json(req, out);
    return ESP_OK;
}

static void reboot_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(400));
    esp_restart();
}

static esp_err_t api_reboot(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_sendstr(req, "rebooting");
    ESP_LOGW(TAG, "reboot requested via web");
    xTaskCreate(reboot_task, "reboot", 2048, NULL, 4, NULL);
    return ESP_OK;
}

static esp_err_t root_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, WEB_PAGE, HTTPD_RESP_USE_STRLEN);
}

/* Legacy single-file upload endpoint (kept for compatibility). */
static esp_err_t upload_handler(httpd_req_t *req)
{
    char query[128], name[64];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        query_val(query, "name", name, sizeof(name)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing name");
        return ESP_OK;
    }
    xSemaphoreTake(g_file_lock, portMAX_DELAY);
    FILE *file = open_upload_file(name);
    esp_err_t err = file ? upload_body(req, file) : ESP_FAIL;
    xSemaphoreGive(g_file_lock);
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "upload failed");
        return ESP_OK;
    }
    httpd_resp_sendstr(req, "uploaded; reboot to run main.js");
    ESP_LOGI(TAG, "Wi-Fi uploaded %s (%d bytes)", name, req->content_len);
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* New endpoints (Dec 12 feature batch)                                */
/* ------------------------------------------------------------------ */

/* Recursive mkdir for a relative path (like open_upload_rel's parent walk). */
static bool mkdirs_rel(const char *rel)
{
    char path[192];
    storage_path(rel, path, sizeof(path));
    for (char *p = path + strlen("/storage/"); *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(path, 0755);
            *p = '/';
        }
    }
    return (mkdir(path, 0755) == 0) || (errno == EEXIST);
}

static esp_err_t api_download(httpd_req_t *req)
{
    char query[192] = {0}, rel[128] = {0};
    httpd_req_get_url_query_str(req, query, sizeof(query));
    query_val(query, "path", rel, sizeof(rel));

    if (!relpath_ok(rel, false)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
        return ESP_OK;
    }
    char full[192];
    storage_path(rel, full, sizeof(full));
    struct stat st;
    if (stat(full, &st) != 0 || S_ISDIR(st.st_mode)) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
        return ESP_OK;
    }
    FILE *f = fopen(full, "rb");
    if (!f) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "open failed");
        return ESP_OK;
    }
    const char *base = strrchr(rel, '/');
    base = base ? base + 1 : rel;
    char disp[160];
    snprintf(disp, sizeof(disp), "attachment; filename=\"%s\"", base);
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Content-Disposition", disp);

    static char buf[2048];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (httpd_resp_send_chunk(req, buf, n) != ESP_OK) break;
    }
    fclose(f);
    httpd_resp_send_chunk(req, NULL, 0);   /* terminate chunked body */
    return ESP_OK;
}

static esp_err_t api_rename(httpd_req_t *req)
{
    char query[384] = {0}, rel[128] = {0}, newname[96] = {0};
    httpd_req_get_url_query_str(req, query, sizeof(query));
    query_val(query, "path", rel, sizeof(rel));
    query_val(query, "name", newname, sizeof(newname));

    if (!relpath_ok(rel, false) || !comp_ok(newname, strlen(newname))) {
        send_json(req, "{\"ok\":false,\"error\":\"bad path/name\"}");
        return ESP_OK;
    }
    /* Split rel into directory + basename; rename within the same dir. */
    char dir[128] = {0}, oldbase[128] = {0};
    const char *slash = strrchr(rel, '/');
    if (slash) {
        snprintf(dir, sizeof(dir), "%.*s", (int)(slash - rel), rel);
        snprintf(oldbase, sizeof(oldbase), "%s", slash + 1);
    } else {
        snprintf(oldbase, sizeof(oldbase), "%s", rel);
    }
    char oldfull[288], newfull[288];
    if (dir[0]) {
        snprintf(oldfull, sizeof(oldfull), "/storage/%s/%s", dir, oldbase);
        snprintf(newfull, sizeof(newfull), "/storage/%s/%s", dir, newname);
    } else {
        snprintf(oldfull, sizeof(oldfull), "/storage/%s", oldbase);
        snprintf(newfull, sizeof(newfull), "/storage/%s", newname);
    }

    xSemaphoreTake(g_file_lock, portMAX_DELAY);
    int rc = rename(oldfull, newfull);
    xSemaphoreGive(g_file_lock);

    if (rc != 0) {
        send_json(req, "{\"ok\":false,\"error\":\"rename failed\"}");
        return ESP_OK;
    }
    char newrel[256];
    if (dir[0]) snprintf(newrel, sizeof(newrel), "%s/%s", dir, newname);
    else        snprintf(newrel, sizeof(newrel), "%s", newname);
    char esc[256];
    json_escape_into(newrel, esc, sizeof(esc));
    char out[320];
    snprintf(out, sizeof(out), "{\"ok\":true,\"path\":\"%s\"}", esc);
    send_json(req, out);
    return ESP_OK;
}

static esp_err_t api_mkdir(httpd_req_t *req)
{
    char query[192] = {0}, rel[128] = {0};
    httpd_req_get_url_query_str(req, query, sizeof(query));
    query_val(query, "path", rel, sizeof(rel));

    if (!relpath_ok(rel, false)) {
        send_json(req, "{\"ok\":false,\"error\":\"bad path\"}");
        return ESP_OK;
    }
    xSemaphoreTake(g_file_lock, portMAX_DELAY);
    bool ok = mkdirs_rel(rel);
    xSemaphoreGive(g_file_lock);
    send_json(req, ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"mkdir failed\"}");
    return ESP_OK;
}

static esp_err_t api_logs(httpd_req_t *req)
{
    char query[64] = {0}, since_s[16] = {0};
    httpd_req_get_url_query_str(req, query, sizeof(query));
    query_val(query, "since", since_s, sizeof(since_s));
    uint32_t total = js_logbuf_count();
    uint32_t start = (uint32_t)atoi(since_s);
    if (start > total) start = total;          /* client caught up */
    if (total - start > 64) start = total - 64; /* cap burst */

    size_t cap = 256 + 64 * 224;
    char *out = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!out) out = heap_caps_malloc(cap, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!out) {
        send_json(req, "{\"error\":\"oom\"}");
        return ESP_OK;
    }
    int o = snprintf(out, cap, "{\"count\":%u,\"lines\":[", (unsigned)total);
    for (uint32_t i = start; i < total && (size_t)o < cap - 256; i++) {
        char line[160], esc[200];
        if (!js_logbuf_get(i, line, sizeof(line))) continue;
        json_escape_into(line, esc, sizeof(esc));
        int w = snprintf(out + o, cap - (size_t)o, "%s\"%s\"", (o > 30) ? "," : "", esc);
        if (w < 0 || (size_t)(o + w) >= cap) break;
        o += w;
    }
    snprintf(out + o, cap - (size_t)o, "]}");
    send_json(req, out);
    heap_caps_free(out);
    return ESP_OK;
}

static esp_err_t api_settings_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, js_settings_json());
    return ESP_OK;
}

static esp_err_t api_services_get(httpd_req_t *req)
{
    char *buf = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) buf = malloc(4096);
    if (!buf) {
        send_json(req, "{\"services\":[]}");
        return ESP_OK;
    }
    js_service_list_json(buf, 4096);
    send_json(req, buf);
    free(buf);
    return ESP_OK;
}

static esp_err_t api_services_post(httpd_req_t *req)
{
    char buf[256];
    int remaining = req->content_len;
    if (remaining <= 0 || remaining > (int)sizeof(buf) - 1) {
        send_json(req, "{\"ok\":false,\"error\":\"bad body\"}");
        return ESP_OK;
    }
    int received = httpd_req_recv(req, buf, remaining);
    if (received <= 0) {
        send_json(req, "{\"ok\":false,\"error\":\"recv failed\"}");
        return ESP_OK;
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        send_json(req, "{\"ok\":false,\"error\":\"bad json\"}");
        return ESP_OK;
    }
    const char *action = cJSON_GetStringValue(cJSON_GetObjectItem(root, "action"));
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(root, "name"));
    bool ok = false;

    if (action && strcmp(action, "boot") == 0) {
        char out[128];
        ok = js_repl_eval_sync("service.boot()", 4000, out, sizeof(out));
    } else if (action && name && name[0]) {
        char safe[40];
        size_t j = 0;
        for (size_t i = 0; name[i] && j + 1 < sizeof(safe); i++) {
            char c = name[i];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.') {
                safe[j++] = c;
            }
        }
        safe[j] = '\0';

        if (strcmp(action, "enable") == 0) {
            ok = js_service_set_enabled(safe, true);
        } else if (strcmp(action, "disable") == 0) {
            ok = js_service_set_enabled(safe, false);
        } else if (safe[0]) {
            char code[128], out[128];
            if (strcmp(action, "start") == 0) {
                snprintf(code, sizeof(code), "service.start(\"%s\")", safe);
                ok = js_repl_eval_sync(code, 4000, out, sizeof(out));
            } else if (strcmp(action, "stop") == 0) {
                snprintf(code, sizeof(code), "service.stop(\"%s\")", safe);
                ok = js_repl_eval_sync(code, 4000, out, sizeof(out));
            } else if (strcmp(action, "unregister") == 0) {
                snprintf(code, sizeof(code), "service.unregister(\"%s\")", safe);
                ok = js_repl_eval_sync(code, 4000, out, sizeof(out));
            }
        }
    }
    cJSON_Delete(root);
    send_json(req, ok ? "{\"ok\":true}" : "{\"ok\":false}");
    return ESP_OK;
}

static esp_err_t api_settings_post(httpd_req_t *req)
{
    char buf[1024];
    int remaining = req->content_len;
    if (remaining <= 0 || remaining > (int)sizeof(buf) - 1) {
        send_json(req, "{\"ok\":false,\"error\":\"bad body size\"}");
        return ESP_OK;
    }
    int received = httpd_req_recv(req, buf, remaining);
    if (received <= 0) {
        send_json(req, "{\"ok\":false,\"error\":\"recv failed\"}");
        return ESP_OK;
    }
    buf[received] = 0;
    /* Drain any leftover bytes. */
    while (received < remaining) {
        int r = httpd_req_recv(req, buf, remaining - received);
        if (r <= 0) break;
        received += r;
    }
    bool ok = js_settings_apply_json(buf);
    ESP_LOGI(TAG, "web settings update -> %s", ok ? "ok" : "FAILED");
    send_json(req, ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"bad json\"}");
    return ESP_OK;
}

static esp_err_t api_sys(httpd_req_t *req)
{
    float t = js_temp_read_c();
    char tbuf[16];
    if (isnan(t)) snprintf(tbuf, sizeof(tbuf), "null");
    else          snprintf(tbuf, sizeof(tbuf), "%.1f", (double)t);
    char out[384];
    snprintf(out, sizeof(out),
        "{\"temp\":%s,\"heapFree\":%u,\"heapMin\":%u,\"psramFree\":%u,"
        "\"uptimeMs\":%lld,\"partition\":\"%s\",\"resetReason\":%d}",
        tbuf,
        (unsigned)esp_get_free_heap_size(),
        (unsigned)esp_get_minimum_free_heap_size(),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
        (long long)(esp_timer_get_time() / 1000),
        js_ota_current_partition(),
        (int)esp_reset_reason());
    send_json(req, out);
    return ESP_OK;
}

static esp_err_t api_cmd(httpd_req_t *req)
{
    char buf[256];
    int remaining = req->content_len;
    if (remaining <= 0 || remaining > (int)sizeof(buf) - 1) {
        send_json(req, "{\"ok\":false,\"error\":\"bad body\"}");
        return ESP_OK;
    }
    int received = httpd_req_recv(req, buf, remaining);
    if (received <= 0) {
        send_json(req, "{\"ok\":false,\"error\":\"recv failed\"}");
        return ESP_OK;
    }
    buf[received] = 0;

    cJSON *j = cJSON_Parse(buf);
    if (!j) {
        send_json(req, "{\"ok\":false,\"error\":\"bad json\"}");
        return ESP_OK;
    }
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(j, "type");
    bool ok = false;
    if (cJSON_IsString(type) && !strcmp(type->valuestring, "led")) {
        const cJSON *r = cJSON_GetObjectItemCaseSensitive(j, "r");
        const cJSON *g = cJSON_GetObjectItemCaseSensitive(j, "g");
        const cJSON *b = cJSON_GetObjectItemCaseSensitive(j, "b");
        if (cJSON_IsNumber(r) && cJSON_IsNumber(g) && cJSON_IsNumber(b)) {
            ok = js_np_web_set((int)r->valuedouble, (int)g->valuedouble, (int)b->valuedouble);
        }
    } else if (cJSON_IsString(type) && !strcmp(type->valuestring, "ledoff")) {
        ok = js_np_web_off();
    } else if (cJSON_IsString(type) && !strcmp(type->valuestring, "tone")) {
        const cJSON *f = cJSON_GetObjectItemCaseSensitive(j, "freq");
        const cJSON *ms = cJSON_GetObjectItemCaseSensitive(j, "ms");
        if (cJSON_IsNumber(f)) {
            ok = js_audio_web_tone((int)f->valuedouble,
                                   cJSON_IsNumber(ms) ? (int)ms->valuedouble : 300);
        }
    }
    cJSON_Delete(j);
    send_json(req, ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"cmd failed (strip/audio not ready?)\"}");
    return ESP_OK;
}

static esp_err_t api_ota_status(httpd_req_t *req)
{
    char out[192];
    snprintf(out, sizeof(out), "{\"ok\":true,\"current\":\"%s\",\"next\":\"%s\"}",
             js_ota_current_partition(), js_ota_next_partition());
    send_json(req, out);
    return ESP_OK;
}

/* Stream an uploaded .bin straight into the inactive OTA slot. */
static esp_err_t api_ota_post(httpd_req_t *req)
{
    int total = req->content_len;
    if (total <= 0 || total > 3 * 1024 * 1024) {
        send_json(req, "{\"ok\":false,\"error\":\"bad image size\"}");
        return ESP_OK;
    }
    ESP_LOGW(TAG, "OTA upload start: %d bytes -> %s", total, js_ota_next_partition());
    if (!js_ota_begin((size_t)total)) {
        send_json(req, "{\"ok\":false,\"error\":\"ota begin failed\"}");
        return ESP_OK;
    }
    static char buf[4096];
    int remaining = total;
    bool ok = true;
    while (remaining > 0) {
        int want = remaining < (int)sizeof(buf) ? remaining : (int)sizeof(buf);
        int r = httpd_req_recv(req, buf, want);
        if (r <= 0) { ok = false; break; }
        if (!js_ota_write(buf, (size_t)r)) { ok = false; break; }
        remaining -= r;
    }
    if (ok) ok = js_ota_finish();     /* verifies the image checksum */
    if (!ok) js_ota_abort();

    ESP_LOGW(TAG, "OTA upload %s", ok ? "OK — rebooting into new image" : "FAILED");
    send_json(req, ok ? "{\"ok\":true,\"rebooting\":true}"
                      : "{\"ok\":false,\"error\":\"ota failed (image rejected?)\"}");
    if (ok) xTaskCreate(reboot_task, "reboot", 2048, NULL, 4, NULL);
    return ESP_OK;
}

/* Stream the running app partition back out as a downloadable .bin. */
static esp_err_t api_firmware_backup(httpd_req_t *req)
{
    long size = js_ota_running_size();
    if (size <= 0) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no running partition");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Content-Disposition",
                       "attachment; filename=\"m5os-firmware.bin\"");
    static char buf[4096];
    for (long off = 0; off < size; off += (long)sizeof(buf)) {
        uint32_t n = (uint32_t)((size - off < (long)sizeof(buf)) ? (size - off) : (long)sizeof(buf));
        long got = js_ota_read_at((uint32_t)off, buf, n);
        if (got <= 0) break;
        if (httpd_resp_send_chunk(req, buf, (size_t)got) != ESP_OK) break;
    }
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

/* Evaluate JS on the main QuickJS loop and return captured console + result. */
static esp_err_t api_eval(httpd_req_t *req)
{
    int len = req->content_len;
    if (len <= 0 || len > 32768) {
        send_json(req, "{\"ok\":false,\"error\":\"bad code size (1..32768)\"}");
        return ESP_OK;
    }
    char *code = heap_caps_malloc((size_t)len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!code) code = heap_caps_malloc((size_t)len + 1, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!code) {
        send_json(req, "{\"ok\":false,\"error\":\"oom\"}");
        return ESP_OK;
    }
    int got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, code + got, len - got);
        if (r <= 0) { heap_caps_free(code); send_json(req, "{\"ok\":false,\"error\":\"recv failed\"}"); return ESP_OK; }
        got += r;
    }
    code[got] = 0;

    char out[1024] = {0};
    bool ok = js_repl_eval_sync(code, 5000, out, sizeof(out));
    heap_caps_free(code);

    if (!ok) {
        send_json(req, "{\"ok\":false,\"error\":\"eval timed out (loop busy?)\"}");
        return ESP_OK;
    }
    bool is_err = (strncmp(out, "ERR:", 4) == 0) || (strstr(out, "\nERR:") != NULL);
    char esc[2048];
    json_escape_into(out, esc, sizeof(esc));
    char *resp = heap_caps_malloc(sizeof(esc) + 64, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!resp) resp = heap_caps_malloc(sizeof(esc) + 64, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!resp) { send_json(req, "{\"ok\":false,\"error\":\"oom\"}"); return ESP_OK; }
    snprintf(resp, sizeof(esc) + 64, "{\"ok\":true,\"err\":%s,\"output\":\"%s\"}",
             is_err ? "true" : "false", esc);
    send_json(req, resp);
    heap_caps_free(resp);
    return ESP_OK;
}

/* Stream the live 320x240 RGB565 framebuffer (?fmt=rle for PackBits16 RLE). */
static esp_err_t api_screen(httpd_req_t *req)
{
    uint16_t *fb = js_display_framebuffer();
    int w = js_display_width(), h = js_display_height();
    if (!fb || w <= 0 || h <= 0) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "display not ready");
        return ESP_OK;
    }
    char query[64] = {0}, fmt[16] = {0};
    httpd_req_get_url_query_str(req, query, sizeof(query));
    query_val(query, "fmt", fmt, sizeof(fmt));

    httpd_resp_set_type(req, "application/octet-stream");
    if (strcmp(fmt, "rle") == 0) {
        static uint16_t out[2048];
        size_t o = 0;
        size_t total = (size_t)w * (size_t)h;
        size_t i = 0;
        while (i < total) {
            if (i + 1 < total && fb[i] == fb[i + 1]) {
                uint16_t c = fb[i];
                size_t run = 2;
                while (i + run < total && fb[i + run] == c && run < 0x7FFF) run++;
                if (o + 2 > 2048) {
                    if (httpd_resp_send_chunk(req, (const char *)out, (ssize_t)(o * 2)) != ESP_OK) return ESP_FAIL;
                    o = 0;
                }
                out[o++] = (uint16_t)(0x8000u | run);
                out[o++] = c;
                i += run;
            } else {
                size_t lit = 1;
                while (i + lit < total && lit < 0x7FFF) {
                    if (i + lit + 2 < total && fb[i + lit] == fb[i + lit + 1] && fb[i + lit] == fb[i + lit + 2]) break;
                    lit++;
                }
                if (o + 1 > 2048) {
                    if (httpd_resp_send_chunk(req, (const char *)out, (ssize_t)(o * 2)) != ESP_OK) return ESP_FAIL;
                    o = 0;
                }
                out[o++] = (uint16_t)lit;
                for (size_t k = 0; k < lit; k++) {
                    if (o >= 2048) {
                        if (httpd_resp_send_chunk(req, (const char *)out, (ssize_t)(o * 2)) != ESP_OK) return ESP_FAIL;
                        o = 0;
                    }
                    out[o++] = fb[i + k];
                }
                i += lit;
            }
        }
        if (o > 0) {
            if (httpd_resp_send_chunk(req, (const char *)out, (ssize_t)(o * 2)) != ESP_OK) return ESP_FAIL;
        }
        httpd_resp_send_chunk(req, NULL, 0);
        return ESP_OK;
    }

    const int chunk_rows = 20;
    for (int y = 0; y < h; y += chunk_rows) {
        int rows = (h - y < chunk_rows) ? (h - y) : chunk_rows;
        if (httpd_resp_send_chunk(req, (const char *)&fb[y * w], (ssize_t)rows * w * 2) != ESP_OK) {
            return ESP_FAIL;
        }
    }
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* Serial PUT task (unchanged protocol)                                */
/* ------------------------------------------------------------------ */

static void serial_task(void *arg) {
    char line[96];
    int pos = 0;
    uart_driver_install(UART_NUM_0, 8192, 0, 0, NULL, 0);
    while (1) {
        uint8_t ch;
        if (uart_read_bytes(UART_NUM_0, &ch, 1, pdMS_TO_TICKS(100)) != 1) continue;
        if (ch == '\n') {
            line[pos] = 0;
            char name[64]; int size = 0;
            if (sscanf(line, "PUT %63s %d", name, &size) == 2 && size >= 0 && size <= 1024 * 1024) {
                xSemaphoreTake(g_file_lock, portMAX_DELAY);
                uart_flush_input(UART_NUM_0);
                FILE *file = open_upload_file(name);
                if (file) {
                    uint8_t buffer[512]; int left = size; int ok = 1;
                    while (left > 0) {
                        int want = left > (int)sizeof(buffer) ? sizeof(buffer) : left;
                        int got = uart_read_bytes(UART_NUM_0, buffer, want, pdMS_TO_TICKS(5000));
                        if (got <= 0 || fwrite(buffer, 1, got, file) != (size_t)got) { ok = 0; break; }
                        left -= got;
                    }
                    fclose(file);
                    uart_write_bytes(UART_NUM_0, ok && left == 0 ? "OK\n" : "ERR\n", ok && left == 0 ? 3 : 4);
                } else uart_write_bytes(UART_NUM_0, "ERR\n", 4);
                xSemaphoreGive(g_file_lock);
            }
            pos = 0;
        } else if (pos < (int)sizeof(line) - 1 && ch >= 32) line[pos++] = ch;
    }
}

/* ------------------------------------------------------------------ */
/* Wi-Fi AP + HTTP server                                              */
/* ------------------------------------------------------------------ */

static void wifi_start(void) {
    httpd_handle_t server = NULL;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    /* 6 sockets handles parallel boot API fetches (/api/list, /status, /ota);
     * 15 s send timeout avoids aborting large responses on brief Wi-Fi stalls. */
    config.stack_size = 8192;   /* 4096 default overflows during FatFS + WL writes */
    config.max_open_sockets = 6;
    config.max_uri_handlers = 32;
    config.recv_wait_timeout = 15;
    config.send_wait_timeout = 15;
    if (httpd_start(&server, &config) != ESP_OK) {
        ESP_LOGE(TAG, "httpd start failed");
        return;
    }

    httpd_uri_t root = { .uri = "/",            .method = HTTP_GET,  .handler = root_handler };
    httpd_uri_t legacy = { .uri = "/upload",    .method = HTTP_POST, .handler = upload_handler };
    httpd_uri_t list = { .uri = "/api/list",    .method = HTTP_GET,  .handler = api_list };
    httpd_uri_t upload = { .uri = "/api/upload", .method = HTTP_POST, .handler = api_upload };
    httpd_uri_t del = { .uri = "/api/delete",   .method = HTTP_POST, .handler = api_delete };
    httpd_uri_t download = { .uri = "/api/download", .method = HTTP_GET,  .handler = api_download };
    httpd_uri_t rename_ = { .uri = "/api/rename",    .method = HTTP_POST, .handler = api_rename };
    httpd_uri_t mkd = { .uri = "/api/mkdir",    .method = HTTP_POST, .handler = api_mkdir };
    httpd_uri_t wifi_get = { .uri = "/api/wifi", .method = HTTP_GET, .handler = api_wifi_get };
    httpd_uri_t wifi_post = { .uri = "/api/wifi", .method = HTTP_POST, .handler = api_wifi_post };
    httpd_uri_t wifi_forget = { .uri = "/api/wifi/forget", .method = HTTP_POST, .handler = api_wifi_forget };
    httpd_uri_t status = { .uri = "/api/status", .method = HTTP_GET, .handler = api_status };
    httpd_uri_t reboot = { .uri = "/api/reboot", .method = HTTP_POST, .handler = api_reboot };
    httpd_uri_t settings_get = { .uri = "/api/settings", .method = HTTP_GET,  .handler = api_settings_get };
    httpd_uri_t settings_post = { .uri = "/api/settings", .method = HTTP_POST, .handler = api_settings_post };
    httpd_uri_t logs = { .uri = "/api/logs", .method = HTTP_GET, .handler = api_logs };
    httpd_uri_t sys = { .uri = "/api/sys", .method = HTTP_GET, .handler = api_sys };
    httpd_uri_t cmd = { .uri = "/api/cmd", .method = HTTP_POST, .handler = api_cmd };
    httpd_uri_t ota_status = { .uri = "/api/ota/status", .method = HTTP_GET,  .handler = api_ota_status };
    httpd_uri_t ota_post = { .uri = "/api/ota", .method = HTTP_POST, .handler = api_ota_post };
    httpd_uri_t fw_backup = { .uri = "/api/firmware/backup", .method = HTTP_GET, .handler = api_firmware_backup };
    httpd_uri_t eval_post = { .uri = "/api/eval", .method = HTTP_POST, .handler = api_eval };
    httpd_uri_t screen_get = { .uri = "/api/screen", .method = HTTP_GET, .handler = api_screen };
    httpd_uri_t services_get = { .uri = "/api/services", .method = HTTP_GET, .handler = api_services_get };
    httpd_uri_t services_post = { .uri = "/api/services", .method = HTTP_POST, .handler = api_services_post };

    httpd_register_uri_handler(server, &root);
    httpd_register_uri_handler(server, &legacy);
    httpd_register_uri_handler(server, &list);
    httpd_register_uri_handler(server, &upload);
    httpd_register_uri_handler(server, &del);
    httpd_register_uri_handler(server, &download);
    httpd_register_uri_handler(server, &rename_);
    httpd_register_uri_handler(server, &mkd);
    httpd_register_uri_handler(server, &wifi_get);
    httpd_register_uri_handler(server, &wifi_post);
    httpd_register_uri_handler(server, &wifi_forget);
    httpd_register_uri_handler(server, &status);
    httpd_register_uri_handler(server, &reboot);
    httpd_register_uri_handler(server, &settings_get);
    httpd_register_uri_handler(server, &settings_post);
    httpd_register_uri_handler(server, &logs);
    httpd_register_uri_handler(server, &sys);
    httpd_register_uri_handler(server, &cmd);
    httpd_register_uri_handler(server, &ota_status);
    httpd_register_uri_handler(server, &ota_post);
    httpd_register_uri_handler(server, &fw_backup);
    httpd_register_uri_handler(server, &eval_post);
    httpd_register_uri_handler(server, &screen_get);
    httpd_register_uri_handler(server, &services_get);
    httpd_register_uri_handler(server, &services_post);

    ESP_LOGI(TAG, "file manager: http://192.168.4.1/ (AP: M5Stack-QuickJS / quickjs123)");
}

void js_transfer_start(void) {
    g_file_lock = xSemaphoreCreateMutex();
    xTaskCreate(serial_task, "js-serial", 4096, NULL, 3, NULL);
    js_wifi_transfer_start();   /* AP + STA bring-up (js_wifi.c) */
    wifi_start();               /* HTTP server */
}