/*
 * M5Stack QuickJS OS — freeze watchdog (js_watchdog)
 *
 * The JS loop runs in the main task; if an app blocks forever inside a
 * native call (the pre-fix neopixel bug did exactly that), no JS-level
 * recovery can run. This module keeps a heartbeat per app_loop() iteration
 * and reboots the system when the loop has been silent for too long.
 */
#ifndef JS_WATCHDOG_H
#define JS_WATCHDOG_H

#include "quickjs.h"

void js_watchdog_init(void);            /* create the monitor task (no JS yet) */
void js_watchdog_beat(void);            /* call once per app_loop() iteration */
void js_watchdog_init_js(JSContext *ctx); /* register the `watchdog` JS object */

#endif /* JS_WATCHDOG_H */
