/*
 * M5Stack Input Component
 *
 * ESP-IDF driver abstraction for M5Stack Fire buttons.
 * The actual implementation is in main/js_input.c.
 */

#include "esp_log.h"

static const char *TAG = "m5stack-input";

void m5stack_input_init(void) {
    ESP_LOGI(TAG, "Input subsystem — see main/js_input.c");
}
