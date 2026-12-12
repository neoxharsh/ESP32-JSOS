/*
 * M5Stack QuickJS OS — log ring buffer (see js_logbuf.h)
 */

#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "js_logbuf.h"

#define LB_LINES   64
#define LB_LINSZ  160

static const char *TAG = "js-logbuf";

static char *s_ring = NULL;              /* LB_LINES * LB_LINSZ, PSRAM */
static uint32_t s_count = 0;             /* total lines stored */
static SemaphoreHandle_t s_lock = NULL;
static vprintf_like_t s_prev_vprintf = NULL;

/* Partial-line accumulator (log writes may split across \n). */
static char s_partial[2 * LB_LINSZ];
static int s_partial_len = 0;

static void lb_store_line(const char *line, int len)
{
    if (!s_ring) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t slot = s_count % LB_LINES;
    char *dst = s_ring + (size_t)slot * LB_LINSZ;
    int n = len < LB_LINSZ - 1 ? len : LB_LINSZ - 1;
    memcpy(dst, line, (size_t)n);
    dst[n] = 0;
    s_count++;
    xSemaphoreGive(s_lock);
}

/* Strip ANSI escape sequences (ESC [ ... final-byte) in place. */
static int lb_strip_ansi(const char *src, char *dst, int cap)
{
    int o = 0;
    for (int i = 0; src[i]; i++) {
        if (src[i] == 0x1b && src[i + 1] == '[') {
            i += 2;
            while (src[i] && !((src[i] >= '@' && src[i] <= '~'))) i++;
            continue;   /* skip the whole sequence */
        }
        if (o < cap - 1) dst[o++] = src[i];
    }
    dst[o] = 0;
    return o;
}

static void lb_flush_partial(void)
{
    if (s_partial_len > 0) {
        char clean[LB_LINSZ];
        lb_strip_ansi(s_partial, clean, sizeof(clean));
        if (clean[0]) lb_store_line(clean, (int)strlen(clean));
        s_partial_len = 0;
    }
}

static void cap_vprintf(const char *fmt, va_list args)
{
    char line[512];
    va_list ap;
    va_copy(ap, args);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n > 0) {
        if (n >= (int)sizeof(line)) n = (int)sizeof(line) - 1;
        for (int i = 0; i < n; i++) {
            if (line[i] == '\n') {
                line[i] = 0;
                /* merge with any partial from previous calls */
                if (s_partial_len + (int)strlen(line) < (int)sizeof(s_partial)) {
                    strcat(s_partial, line);
                    lb_flush_partial();
                } else {
                    s_partial_len = 0;   /* overflow — drop, keep resynced */
                }
            } else if (s_partial_len < (int)sizeof(s_partial) - 1) {
                s_partial[s_partial_len++] = line[i];
                s_partial[s_partial_len] = 0;
            }
        }
    }
    if (s_prev_vprintf) s_prev_vprintf(fmt, args);
}

void js_logbuf_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_ring = heap_caps_malloc((size_t)LB_LINES * LB_LINSZ, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_ring) {
        ESP_LOGW(TAG, "no PSRAM for log ring — web logs disabled");
        return;
    }
    memset(s_ring, 0, (size_t)LB_LINES * LB_LINSZ);
    s_prev_vprintf = esp_log_set_vprintf(cap_vprintf);
    ESP_LOGI(TAG, "log ring active (%d lines) — web /api/logs tailing on", LB_LINES);
}

uint32_t js_logbuf_count(void)
{
    return s_count;
}

bool js_logbuf_get(uint32_t idx, char *buf, int sz)
{
    if (!s_ring || idx >= s_count || sz <= 0) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t slot = idx % LB_LINES;
    /* idx may have been overwritten if it fell out of the ring. */
    bool fresh = (s_count - idx) <= LB_LINES;
    snprintf(buf, (size_t)sz, "%s", fresh ? s_ring + (size_t)slot * LB_LINSZ : "");
    xSemaphoreGive(s_lock);
    return fresh;
}
