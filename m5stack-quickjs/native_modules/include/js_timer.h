/*
 * M5Stack QuickJS OS — Non-blocking JS Timers (js_timer)
 *
 *   setTimeout(fn, delayMs?, ...args)   -> timerId
 *   setInterval(fn, intervalMs?, ...args) -> timerId
 *   clearTimeout(timerId)
 *   clearInterval(timerId)
 */

#ifndef JS_TIMER_H
#define JS_TIMER_H

#include <stdbool.h>
#include <stdint.h>
#include "quickjs.h"

void js_timer_init(JSContext *ctx);
void js_timer_poll(JSContext *ctx);
int js_timer_active_count(void);
bool js_timer_clear(JSContext *ctx, int32_t id);

#endif /* JS_TIMER_H */
