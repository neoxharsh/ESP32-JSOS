/*
 * M5Stack QuickJS OS — MQTT client (js_mqtt)
 *
 * Thread-safety design: the IDF MQTT stack runs its own task and delivers
 * events there — QuickJS must never be touched from that task. So incoming
 * messages are copied into a FreeRTOS queue by the event handler, and JS
 * drains them with mqtt.poll() from the app loop.
 *
 * JS API:
 *   mqtt.setup(broker, port?, clientId?, user?, pass?) -> bool
 *   mqtt.status()      -> {connected, broker, port}
 *   mqtt.subscribe(t, qos?) / mqtt.unsubscribe(t)
 *   mqtt.publish(topic, payload, retain?) -> queued bytes | -1
 *   mqtt.poll()        -> {topic, payload} | null   (call every loop)
 *   mqtt.stop()
 *
 * Note: messages larger than the client buffer arrive as several DATA
 * events; each event is delivered as its own poll() entry (fine for
 * typical telemetry/notification payloads).
 */
#ifndef JS_MQTT_H
#define JS_MQTT_H

#include "quickjs.h"

void js_mqtt_init_js(JSContext *ctx);

#endif /* JS_MQTT_H */
