/*
 * M5Stack QuickJS OS — Wi-Fi CSI capture + gateway probe (js_csi)
 */

#include <string.h>
#include <math.h>
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "lwip/ip4_addr.h"

#include "js_csi.h"

static const char *TAG = "js-csi";

#define CSI_RING_CAP 16
#define CSI_RAW_LEN  128

typedef struct {
    int8_t   iq[CSI_RAW_LEN];
    int8_t   rssi;
    uint8_t  channel;
    bool     first_word_invalid;
    uint32_t seq;
} csi_slot_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static csi_slot_t   s_ring[CSI_RING_CAP];
static int          s_head = 0;
static int          s_tail = 0;
static uint32_t     s_seq  = 0;

static volatile bool s_active = false;
static volatile bool s_probe_stop = false;
static TaskHandle_t  s_probe_task = NULL;
static int           s_probe_hz = 25;

static bool    s_have_bssid = false;
static uint8_t s_target_bssid[6] = {0};
static int8_t  s_last_rssi = -100;
static uint8_t s_last_chan = 0;

static int64_t  s_rate_t0 = 0;
static uint32_t s_rate_c0 = 0;
static int      s_rate_hz = 0;

/* Standard 16-bit Internet checksum for ICMP echo probe */
static uint16_t icmp_checksum(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t sum = 0;
    while (len > 1) {
        sum += (uint32_t)((p[0] << 8) | p[1]);
        p += 2;
        len -= 2;
    }
    if (len == 1) sum += (uint32_t)(p[0] << 8);
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)(~sum);
}

static void IRAM_ATTR csi_rx_cb(void *ctx, wifi_csi_info_t *data)
{
    (void)ctx;
    if (!s_active || !data || !data->buf || data->len < CSI_RAW_LEN) return;

    if (s_have_bssid) {
        if (memcmp(data->mac, s_target_bssid, 6) != 0) return;
    } else {
        /* If STA is not associated, lock onto the first strong transmitter */
        if (data->rx_ctrl.rssi < -88) return;
        memcpy(s_target_bssid, data->mac, 6);
        s_have_bssid = true;
    }

    portENTER_CRITICAL(&s_lock);
    csi_slot_t *slot = &s_ring[s_head];
    memcpy(slot->iq, data->buf, CSI_RAW_LEN);
    slot->rssi = (int8_t)data->rx_ctrl.rssi;
    slot->channel = (uint8_t)data->rx_ctrl.channel;
    slot->first_word_invalid = data->first_word_invalid;
    slot->seq = ++s_seq;

    s_head = (s_head + 1) % CSI_RING_CAP;
    if (s_head == s_tail) {
        s_tail = (s_tail + 1) % CSI_RING_CAP; /* drop oldest */
    }
    s_last_rssi = slot->rssi;
    s_last_chan = slot->channel;
    portEXIT_CRITICAL(&s_lock);
}

static void csi_probe_task(void *arg)
{
    (void)arg;
    int sock = lwip_socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (sock < 0) {
        ESP_LOGW(TAG, "raw ICMP socket failed; relying on beacons/traffic");
        s_probe_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    uint16_t seq_no = 0;
    uint8_t rx_buf[128];
    uint8_t pkt[32];

    while (!s_probe_stop) {
        int delay_ms = (s_probe_hz > 0) ? (1000 / s_probe_hz) : 100;
        if (delay_ms < 20) delay_ms = 20;

        esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        esp_netif_ip_info_t ip_info;
        if (sta && esp_netif_get_ip_info(sta, &ip_info) == ESP_OK && ip_info.gw.addr != 0) {
            /* Refresh connected AP BSSID if needed */
            if (!s_have_bssid) {
                wifi_ap_record_t ap;
                if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                    memcpy(s_target_bssid, ap.bssid, 6);
                    s_have_bssid = true;
                }
            }

            memset(pkt, 0, sizeof(pkt));
            pkt[0] = 8; /* ICMP Echo Request */
            pkt[1] = 0;
            pkt[4] = 0x4D; pkt[5] = 0x35; /* ID "M5" */
            seq_no++;
            pkt[6] = (uint8_t)(seq_no >> 8);
            pkt[7] = (uint8_t)(seq_no & 0xFF);
            uint16_t csum = icmp_checksum(pkt, sizeof(pkt));
            pkt[2] = (uint8_t)(csum >> 8);
            pkt[3] = (uint8_t)(csum & 0xFF);

            struct sockaddr_in dst;
            memset(&dst, 0, sizeof(dst));
            dst.sin_family = AF_INET;
            dst.sin_addr.s_addr = ip_info.gw.addr;
            lwip_sendto(sock, pkt, sizeof(pkt), 0, (struct sockaddr *)&dst, sizeof(dst));

            /* Drain any pending ICMP replies non-blocking */
            while (lwip_recvfrom(sock, rx_buf, sizeof(rx_buf), MSG_DONTWAIT, NULL, NULL) > 0) {}
        }

        vTaskDelay(pdMS_TO_TICKS(delay_ms));
    }

    lwip_close(sock);
    s_probe_task = NULL;
    vTaskDelete(NULL);
}

bool js_csi_start_raw(int probe_hz)
{
    if (probe_hz < 0) probe_hz = 0;
    if (probe_hz > 50) probe_hz = 50;

    if (s_active) js_csi_stop_raw();

    portENTER_CRITICAL(&s_lock);
    s_head = s_tail = 0;
    s_seq = 0;
    s_last_rssi = -100;
    s_last_chan = 0;
    portEXIT_CRITICAL(&s_lock);

    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        memcpy(s_target_bssid, ap.bssid, 6);
        s_have_bssid = true;
    } else {
        memset(s_target_bssid, 0, 6);
        s_have_bssid = false;
    }

    wifi_csi_config_t cfg = {
        .lltf_en = true,
        .htltf_en = false,
        .stbc_htltf2_en = false,
        .ltf_merge_en = false,
        .channel_filter_en = false,
        .manu_scale = false,
        .shift = 0,
        .dump_ack_en = false,
    };

    esp_err_t err = esp_wifi_set_csi_config(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_set_csi_config failed: 0x%x", err);
        return false;
    }
    err = esp_wifi_set_csi_rx_cb(csi_rx_cb, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_set_csi_rx_cb failed: 0x%x", err);
        return false;
    }
    s_active = true;
    err = esp_wifi_set_csi(true);
    if (err != ESP_OK) {
        s_active = false;
        ESP_LOGE(TAG, "esp_wifi_set_csi(true) failed: 0x%x", err);
        return false;
    }

    s_rate_t0 = esp_timer_get_time();
    s_rate_c0 = 0;
    s_rate_hz = 0;
    s_probe_hz = probe_hz;

    if (probe_hz > 0) {
        s_probe_stop = false;
        xTaskCreate(csi_probe_task, "csi_probe", 3072, NULL, 3, &s_probe_task);
    }

    ESP_LOGI(TAG, "CSI started (probe=%d Hz, bssid_locked=%d)", probe_hz, (int)s_have_bssid);
    return true;
}

void js_csi_stop_raw(void)
{
    s_active = false;
    esp_wifi_set_csi(false);
    esp_wifi_set_csi_rx_cb(NULL, NULL);

    if (s_probe_task) {
        s_probe_stop = true;
        for (int i = 0; i < 30 && s_probe_task != NULL; i++) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    ESP_LOGI(TAG, "CSI stopped (total frames=%lu)", (unsigned long)s_seq);
}

bool js_csi_is_active_raw(void)
{
    return s_active;
}

uint32_t js_csi_count_raw(void)
{
    return s_seq;
}

/* Pop oldest unread CSI slot, extract 52 active OFDM subcarriers (-26..-1, +1..+26),
 * and normalize amplitudes by frame RMS energy to reject hardware AGC gain steps. */
bool js_csi_pop_amps_raw(float *amps_out, int max_sub,
                             int *out_n, int *out_rssi, uint32_t *out_seq)
{
    if (!amps_out || max_sub < JS_CSI_SUBCARRIERS) return false;

    csi_slot_t slot;
    bool got = false;
    portENTER_CRITICAL(&s_lock);
    if (s_tail != s_head) {
        slot = s_ring[s_tail];
        s_tail = (s_tail + 1) % CSI_RING_CAP;
        got = true;
    }
    portEXIT_CRITICAL(&s_lock);
    if (!got) return false;

    int k = 0;
    /* Lower half: indices 38..63 (-26..-1) */
    for (int i = 38; i <= 63; i++) {
        float im = (float)slot.iq[2 * i];
        float re = (float)slot.iq[2 * i + 1];
        amps_out[k++] = sqrtf(re * re + im * im);
    }
    /* Upper half: indices 1..26 (+1..+26) */
    for (int i = 1; i <= 26; i++) {
        float im = (float)slot.iq[2 * i];
        float re = (float)slot.iq[2 * i + 1];
        amps_out[k++] = sqrtf(re * re + im * im);
    }

    /* Hardware quirk: index 1 (bytes 2..3) may be invalid if first_word_invalid is set */
    if (slot.first_word_invalid) {
        amps_out[26] = amps_out[27];
    }

    float sq = 0.0f;
    for (int i = 0; i < JS_CSI_SUBCARRIERS; i++) sq += amps_out[i] * amps_out[i];
    float rms = sqrtf(sq / (float)JS_CSI_SUBCARRIERS);
    if (rms > 1e-3f) {
        float inv = 1.0f / rms;
        for (int i = 0; i < JS_CSI_SUBCARRIERS; i++) amps_out[i] *= inv;
    }

    if (out_n)    *out_n    = JS_CSI_SUBCARRIERS;
    if (out_rssi) *out_rssi = slot.rssi;
    if (out_seq)  *out_seq  = slot.seq;
    return true;
}

/* ------------------------------------------------------------------ */
/* JS bindings                                                         */
/* ------------------------------------------------------------------ */

static JSValue js_csi_start(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int32_t hz = 25;
    if (argc >= 1 && JS_ToInt32(ctx, &hz, argv[0]))
        return JS_ThrowTypeError(ctx, "csi.start(probeHz?)");
    return JS_NewBool(ctx, js_csi_start_raw(hz));
}

static JSValue js_csi_stop(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    js_csi_stop_raw();
    return JS_TRUE;
}

static JSValue js_csi_active(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewBool(ctx, js_csi_is_active_raw());
}

static JSValue js_csi_stats(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int64_t now = esp_timer_get_time();
    if (now - s_rate_t0 >= 1000000) {
        uint32_t c = s_seq;
        s_rate_hz = (int)((c - s_rate_c0) * 1000000LL / (now - s_rate_t0));
        s_rate_c0 = c;
        s_rate_t0 = now;
    }

    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "active", JS_NewBool(ctx, s_active));
    JS_SetPropertyStr(ctx, o, "count", JS_NewInt32(ctx, (int32_t)s_seq));
    JS_SetPropertyStr(ctx, o, "rateHz", JS_NewInt32(ctx, s_rate_hz));
    JS_SetPropertyStr(ctx, o, "rssi", JS_NewInt32(ctx, s_last_rssi));
    JS_SetPropertyStr(ctx, o, "channel", JS_NewInt32(ctx, s_last_chan));
    JS_SetPropertyStr(ctx, o, "hasTargetMac", JS_NewBool(ctx, s_have_bssid));
    return o;
}

static JSValue js_csi_read_amps(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    float amps[JS_CSI_SUBCARRIERS];
    int n = 0;
    if (!js_csi_pop_amps_raw(amps, JS_CSI_SUBCARRIERS, &n, NULL, NULL)) {
        return JS_NULL;
    }
    JSValue arr = JS_NewArray(ctx);
    for (int i = 0; i < n; i++) {
        JS_SetPropertyUint32(ctx, arr, (uint32_t)i, JS_NewFloat64(ctx, (double)amps[i]));
    }
    return arr;
}

static const JSCFunctionListEntry csi_funcs[] = {
    JS_CFUNC_DEF("start",    1, js_csi_start),
    JS_CFUNC_DEF("stop",     0, js_csi_stop),
    JS_CFUNC_DEF("active",   0, js_csi_active),
    JS_CFUNC_DEF("stats",    0, js_csi_stats),
    JS_CFUNC_DEF("readAmps", 0, js_csi_read_amps),
};

void js_csi_init(JSContext *ctx)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue csi = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, csi, csi_funcs, sizeof(csi_funcs) / sizeof(csi_funcs[0]));
    JS_SetPropertyStr(ctx, global, "csi", csi);
    JS_FreeValue(ctx, global);
    ESP_LOGI(TAG, "CSI module registered");
}
