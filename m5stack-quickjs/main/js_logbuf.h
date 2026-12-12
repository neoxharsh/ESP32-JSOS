/*
 * M5Stack QuickJS OS — log ring buffer for the web UI (js_logbuf)
 *
 * Hooks esp_log's vprintf, keeps the last N lines (ANSI colors stripped)
 * in a PSRAM ring, and exposes them to the web configurator so the device
 * console can be tailed from a browser without a USB cable.
 */
#ifndef JS_LOGBUF_H
#define JS_LOGBUF_H

#include <stdint.h>
#include <stdbool.h>

void js_logbuf_init(void);                       /* install the hook — call FIRST in app_main */
uint32_t js_logbuf_count(void);                  /* total lines logged so far */
bool js_logbuf_get(uint32_t idx, char *buf, int sz); /* copy line idx (0-based) */

#endif /* JS_LOGBUF_H */
