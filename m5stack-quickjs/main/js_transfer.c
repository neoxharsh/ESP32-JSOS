#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/uart.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_http_server.h"
#include "js_app_loader.h"
#include "js_transfer.h"

static const char *TAG = "js-transfer";
static SemaphoreHandle_t g_file_lock;

static int safe_name(const char *name) {
    if (!name || !name[0] || name[0] == '/' || strchr(name, '\\')) return 0;
    const char *p = name;
    while ((p = strstr(p, "..")) != NULL) {
        if ((p == name || p[-1] == '/') && (p[2] == 0 || p[2] == '/')) return 0;
        p += 2;
    }
    return 1;
}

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

static esp_err_t upload_body(httpd_req_t *req, const char *name) {
    FILE *file = open_upload_file(name);
    if (!file) return ESP_FAIL;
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

static esp_err_t root_handler(httpd_req_t *req) {
    static const char page[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<title>QuickJS Apps</title><h2>M5Stack QuickJS</h2>"
        "<p>Upload a JavaScript app. Use <b>main.js</b> as the boot app.</p>"
        "<input id=f type=file><button onclick=send()>Upload</button>"
        "<pre id=o></pre><script>async function send(){let f=document.querySelector('#f').files[0];"
        "if(!f)return;o.textContent='Uploading...';let r=await fetch('/upload?name='+"
        "encodeURIComponent(f.name),{method:'POST',body:f});o.textContent=await r.text()}</script>";
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t upload_handler(httpd_req_t *req) {
    char query[128], name[64];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "name", name, sizeof(name)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing name");
        return ESP_OK;
    }
    xSemaphoreTake(g_file_lock, portMAX_DELAY);
    esp_err_t err = upload_body(req, name);
    xSemaphoreGive(g_file_lock);
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "upload failed");
        return ESP_OK;
    }
    httpd_resp_sendstr(req, "uploaded; reboot to run main.js");
    ESP_LOGI(TAG, "Wi-Fi uploaded %s (%d bytes)", name, req->content_len);
    return ESP_OK;
}

static void wifi_start(void) {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    wifi_config_t ap = { 0 };
    strcpy((char *)ap.ap.ssid, "M5Stack-QuickJS");
    strcpy((char *)ap.ap.password, "quickjs123");
    ap.ap.ssid_len = strlen("M5Stack-QuickJS");
    ap.ap.channel = 1;
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    ESP_ERROR_CHECK(esp_wifi_start());

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_open_sockets = 1;
    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) == ESP_OK) {
        httpd_uri_t root = { .uri = "/", .method = HTTP_GET, .handler = root_handler };
        httpd_uri_t upload = { .uri = "/upload", .method = HTTP_POST, .handler = upload_handler };
        httpd_register_uri_handler(server, &root);
        httpd_register_uri_handler(server, &upload);
    }
    ESP_LOGI(TAG, "Wi-Fi AP: M5Stack-QuickJS / quickjs123 — http://192.168.4.1/");
}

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

void js_transfer_start(void) {
    g_file_lock = xSemaphoreCreateMutex();
    xTaskCreate(serial_task, "js-serial", 4096, NULL, 3, NULL);
    wifi_start();
}
