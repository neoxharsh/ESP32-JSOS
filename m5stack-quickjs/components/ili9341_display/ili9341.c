/*
 * ILI9341 Display Component — Dummy Stub
 *
 * The actual ILI9341 initialization and display bindings are in
 * main/js_display.c. This component exists for ESP-IDF component
 * hierarchy compliance only.
 */

#include "esp_log.h"

static const char *TAG = "ili9341";

void ili9341_init(void) {
    /* No-op: real init is in js_display_hw_init() */
}
