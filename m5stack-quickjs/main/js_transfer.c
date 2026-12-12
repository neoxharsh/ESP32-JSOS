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
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_heap_caps.h"
#include "cJSON.h"

#include "esp_http_server.h"
#include "js_app_loader.h"
#include "js_transfer.h"
#include "js_wifi.h"
#include "web_ui.h"

static const char *TAG = "js-transfer";
static SemaphoreHandle_t g_file_lock;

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
    char buffer[1024];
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
    httpd_query_key_value(query, "path", rel, sizeof(rel));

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
    httpd_query_key_value(query, "path", dir, sizeof(dir));
    httpd_query_key_value(query, "name", name, sizeof(name));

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
    httpd_query_key_value(query, "path", rel, sizeof(rel));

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
    int rc = unlink("/storage/wifi.json");
    xSemaphoreGive(g_file_lock);
    send_json(req, rc == 0 ? "{\"ok\":true}" : "{\"ok\":false}");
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
        httpd_query_key_value(query, "name", name, sizeof(name)) != ESP_OK) {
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
    config.max_open_sockets = 3;
    config.max_uri_handlers = 16;
    if (httpd_start(&server, &config) != ESP_OK) {
        ESP_LOGE(TAG, "httpd start failed");
        return;
    }

    httpd_uri_t root = { .uri = "/",            .method = HTTP_GET,  .handler = root_handler };
    httpd_uri_t legacy = { .uri = "/upload",    .method = HTTP_POST, .handler = upload_handler };
    httpd_uri_t list = { .uri = "/api/list",    .method = HTTP_GET,  .handler = api_list };
    httpd_uri_t upload = { .uri = "/api/upload", .method = HTTP_POST, .handler = api_upload };
    httpd_uri_t del = { .uri = "/api/delete",   .method = HTTP_POST, .handler = api_delete };
    httpd_uri_t wifi_get = { .uri = "/api/wifi", .method = HTTP_GET, .handler = api_wifi_get };
    httpd_uri_t wifi_post = { .uri = "/api/wifi", .method = HTTP_POST, .handler = api_wifi_post };
    httpd_uri_t wifi_forget = { .uri = "/api/wifi/forget", .method = HTTP_POST, .handler = api_wifi_forget };
    httpd_uri_t status = { .uri = "/api/status", .method = HTTP_GET, .handler = api_status };
    httpd_uri_t reboot = { .uri = "/api/reboot", .method = HTTP_POST, .handler = api_reboot };

    httpd_register_uri_handler(server, &root);
    httpd_register_uri_handler(server, &legacy);
    httpd_register_uri_handler(server, &list);
    httpd_register_uri_handler(server, &upload);
    httpd_register_uri_handler(server, &del);
    httpd_register_uri_handler(server, &wifi_get);
    httpd_register_uri_handler(server, &wifi_post);
    httpd_register_uri_handler(server, &wifi_forget);
    httpd_register_uri_handler(server, &status);
    httpd_register_uri_handler(server, &reboot);

    ESP_LOGI(TAG, "file manager: http://192.168.4.1/ (AP: M5Stack-QuickJS / quickjs123)");
}

void js_transfer_start(void) {
    g_file_lock = xSemaphoreCreateMutex();
    xTaskCreate(serial_task, "js-serial", 4096, NULL, 3, NULL);
    js_wifi_transfer_start();   /* AP + STA bring-up (js_wifi.c) */
    wifi_start();               /* HTTP server */
}