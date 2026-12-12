/*
 * M5Stack QuickJS OS — MQTT client (see js_mqtt.h)
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_mac.h"
#include "mqtt_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "js_mqtt.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-mqtt";

#define MQ_MSG_QUEUE   8
#define MQ_TOPIC_MAX   96
#define MQ_PAYLOAD_MAX 512

typedef struct {
    char topic[MQ_TOPIC_MAX];
    char payload[MQ_PAYLOAD_MAX];
    int  payload_len;
} mq_msg_t;

static esp_mqtt_client_handle_t s_client = NULL;
static QueueHandle_t s_q = NULL;
static volatile bool s_connected = false;
static char s_broker[64] = {0};
static int s_port = 1883;
static uint32_t s_dropped = 0;

/* ------------------------------------------------------------------ */
/* Event handler — runs in the MQTT task: queue ops only, no JS!       */
/* ------------------------------------------------------------------ */

static void mqtt_event_handler(void *handler_args, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    switch (event_id) {
    case MQTT_EVENT_CONNECTED:
        s_connected = true;
        ESP_LOGI(TAG, "connected to %s:%d", s_broker, s_port);
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_connected = false;
        ESP_LOGW(TAG, "disconnected");
        break;
    case MQTT_EVENT_DATA: {
        esp_mqtt_event_handle_t e = event_data;
        mq_msg_t m;
        int tn = e->topic_len < MQ_TOPIC_MAX - 1 ? e->topic_len : MQ_TOPIC_MAX - 1;
        memcpy(m.topic, e->topic, (size_t)tn);
        m.topic[tn] = 0;
        int pn = e->data_len < MQ_PAYLOAD_MAX ? e->data_len : MQ_PAYLOAD_MAX;
        memcpy(m.payload, e->data, (size_t)pn);
        m.payload_len = pn;
        if (s_q) {
            if (xQueueSend(s_q, &m, 0) != pdTRUE) {
                s_dropped++;
                if ((s_dropped % 16) == 1)
                    ESP_LOGW(TAG, "msg queue full — dropped %u total", (unsigned)s_dropped);
            }
        }
        break;
    }
    case MQTT_EVENT_ERROR:
        ESP_LOGW(TAG, "client error");
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* JS API                                                              */
/* ------------------------------------------------------------------ */

static JSValue js_mqtt_setup(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_ThrowTypeError(ctx, "mqtt.setup(broker, port?, clientId?, user?, pass?)");
    const char *broker = JS_ToCString(ctx, argv[0]);
    if (!broker) return JS_EXCEPTION;

    int port = 1883;
    if (argc >= 2) JS_ToInt32(ctx, &port, argv[1]);
    const char *cid = (argc >= 3) ? JS_ToCString(ctx, argv[2]) : NULL;
    const char *user = (argc >= 4) ? JS_ToCString(ctx, argv[3]) : NULL;
    const char *pass = (argc >= 5) ? JS_ToCString(ctx, argv[4]) : NULL;

    if (s_client) {
        esp_mqtt_client_stop(s_client);
        esp_mqtt_client_destroy(s_client);
        s_client = NULL;
        s_connected = false;
    }
    if (!s_q) s_q = xQueueCreate(MQ_MSG_QUEUE, sizeof(mq_msg_t));

    char uri[96];
    snprintf(uri, sizeof(uri), "mqtt://%s:%d", broker, port);

    char def_cid[32];
    if (!cid) {
        uint8_t mac[6];
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        snprintf(def_cid, sizeof(def_cid), "m5os-%02X%02X%02X%02X",
                 mac[2], mac[3], mac[4], mac[5]);
    }

    esp_mqtt_client_config_t cfg = {
        .broker = { .address = { .uri = uri } },
        .credentials = { .client_id = cid ? cid : def_cid },
        .network = { .timeout_ms = 10000 },
        .task = { .priority = 5, .stack_size = 8192 },
        .buffer = { .size = 2048, .out_size = 1024 },
    };
    if (user) cfg.credentials.username = user;
    if (pass) cfg.credentials.authentication.password = pass;

    s_client = esp_mqtt_client_init(&cfg);
    if (!s_client) {
        ESP_LOGE(TAG, "client_init failed");
        JS_FreeCString(ctx, broker); JS_FreeCString(ctx, cid);
        JS_FreeCString(ctx, user); JS_FreeCString(ctx, pass);
        return JS_FALSE;
    }
    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    esp_mqtt_client_start(s_client);

    snprintf(s_broker, sizeof(s_broker), "%s", broker);
    s_port = port;
    ESP_LOGI(TAG, "setup %s (client %s)", uri, cid ? cid : def_cid);

    JS_FreeCString(ctx, broker); JS_FreeCString(ctx, cid);
    JS_FreeCString(ctx, user); JS_FreeCString(ctx, pass);
    return JS_TRUE;
}

static JSValue js_mqtt_status(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "connected", JS_NewBool(ctx, s_connected));
    JS_SetPropertyStr(ctx, o, "broker", JS_NewString(ctx, s_broker));
    JS_SetPropertyStr(ctx, o, "port", JS_NewInt32(ctx, s_port));
    JS_SetPropertyStr(ctx, o, "dropped", JS_NewInt32(ctx, (int32_t)s_dropped));
    return o;
}

static JSValue js_mqtt_subscribe(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_client || argc < 1) return JS_FALSE;
    const char *topic = JS_ToCString(ctx, argv[0]);
    if (!topic) return JS_EXCEPTION;
    int qos = 0;
    if (argc >= 2) JS_ToInt32(ctx, &qos, argv[1]);
    int id = esp_mqtt_client_subscribe(s_client, topic, qos);
    JS_FreeCString(ctx, topic);
    return JS_NewInt32(ctx, id);
}

static JSValue js_mqtt_unsubscribe(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_client || argc < 1) return JS_FALSE;
    const char *topic = JS_ToCString(ctx, argv[0]);
    if (!topic) return JS_EXCEPTION;
    int id = esp_mqtt_client_unsubscribe(s_client, topic);
    JS_FreeCString(ctx, topic);
    return JS_NewInt32(ctx, id);
}

static JSValue js_mqtt_publish(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_client || argc < 2) return JS_NewInt32(ctx, -1);
    const char *topic = JS_ToCString(ctx, argv[0]);
    const char *payload = JS_ToCString(ctx, argv[1]);
    if (!topic || !payload) {
        JS_FreeCString(ctx, topic); JS_FreeCString(ctx, payload);
        return JS_NewInt32(ctx, -1);
    }
    int retain = 0;
    if (argc >= 3) JS_ToInt32(ctx, &retain, argv[2]);
    int id = esp_mqtt_client_publish(s_client, topic, payload, 0, 0, retain);
    JS_FreeCString(ctx, topic);
    JS_FreeCString(ctx, payload);
    return JS_NewInt32(ctx, id);
}

static JSValue js_mqtt_poll(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_q) return JS_NULL;
    mq_msg_t m;
    if (xQueueReceive(s_q, &m, 0) != pdTRUE) return JS_NULL;
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "topic", JS_NewStringLen(ctx, m.topic, strlen(m.topic)));
    JS_SetPropertyStr(ctx, o, "payload", JS_NewStringLen(ctx, m.payload, (size_t)m.payload_len));
    return o;
}

static JSValue js_mqtt_stop(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (s_client) {
        esp_mqtt_client_stop(s_client);
        esp_mqtt_client_destroy(s_client);
        s_client = NULL;
        s_connected = false;
        ESP_LOGI(TAG, "stopped");
    }
    return JS_TRUE;
}

void js_mqtt_init_js(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);
    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("setup",       5, js_mqtt_setup),
        JS_CFUNC_DEF("status",      0, js_mqtt_status),
        JS_CFUNC_DEF("subscribe",   2, js_mqtt_subscribe),
        JS_CFUNC_DEF("unsubscribe", 1, js_mqtt_unsubscribe),
        JS_CFUNC_DEF("publish",     3, js_mqtt_publish),
        JS_CFUNC_DEF("poll",        0, js_mqtt_poll),
        JS_CFUNC_DEF("stop",        0, js_mqtt_stop),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));
    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "mqtt", obj);
}
