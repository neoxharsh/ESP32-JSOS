/*
 * M5Stack QuickJS OS — internal temperature sensor (js_temp)
 *
 * ESP32 die temperature via esp_driver_tsens. Install/read/uninstall per
 * call keeps power draw at zero between reads. The reading reflects the
 * die (Wi-Fi + CPU load heat it); treat it as a health/overload indicator,
 * not an ambient thermometer.
 */
#ifndef JS_TEMP_H
#define JS_TEMP_H

#include "quickjs.h"

float js_temp_read_c(void);            /* Celsius, NAN on failure (C-side) */
void  js_temp_init_js(JSContext *ctx); /* register the `temp` JS object */

#endif /* JS_TEMP_H */
