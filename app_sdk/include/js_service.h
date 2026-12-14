/*
 * M5Stack QuickJS OS — Background Service / Daemon Registry (js_service)
 *
 * Persistent background JS services that survive foreground app switches
 * and menu ticks, plus auto-start from /storage/services/ at boot.
 *
 * JS API:
 *   service.register(name, fn, intervalMs?) -> bool
 *   service.unregister(name)                -> bool
 *   service.start(name)                     -> bool
 *   service.stop(name)                      -> bool
 *   service.enable(name, enabled)           -> bool
 *   service.isEnabled(name)                 -> bool
 *   service.list()                          -> [{name, registered, running, enabled, intervalMs, runs, lastMs, lastErr}]
 *   service.boot()                          -> int (services started)
 */

#ifndef JS_SERVICE_H
#define JS_SERVICE_H

#include <stdbool.h>
#include <stddef.h>
#include "quickjs.h"

void js_service_init(JSContext *ctx);
void js_service_boot(void);
void js_service_poll(JSContext *ctx);

bool js_service_start_by_name(const char *name);
bool js_service_stop_by_name(const char *name);
bool js_service_set_enabled(const char *name, bool enabled);
bool js_service_is_enabled(const char *name);
int  js_service_count(void);
void js_service_list_json(char *buf, size_t sz);

#endif /* JS_SERVICE_H */
