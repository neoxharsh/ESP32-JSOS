#ifndef APP_SDK_ESP_TIMER_H
#define APP_SDK_ESP_TIMER_H

#include <stdint.h>

/* Microseconds elapsed since boot (exported by ESP32-JSOS firmware). */
int64_t esp_timer_get_time(void);

#endif /* APP_SDK_ESP_TIMER_H */
