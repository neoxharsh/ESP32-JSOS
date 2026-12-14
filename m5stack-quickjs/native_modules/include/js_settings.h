/*
 * M5Stack QuickJS OS — persistent settings (js_settings)
 *
 * Key/value store persisted to /storage/settings.json. Visible and editable
 * from the web configurator (GET/POST /api/settings). Consumers:
 *   bootApp        -> main.js auto-launches an app at boot ("" = menu)
 *   autoNtp        -> js_wifi syncs the clock after every Wi-Fi connect
 *   ntpServer      -> NTP server override for auto-sync
 *   volume / ledBrightness / weather* -> read by apps / web UI
 */
#ifndef JS_SETTINGS_H
#define JS_SETTINGS_H

#include <stdbool.h>
#include "quickjs.h"

void js_settings_init(void);                 /* load settings.json (after storage init) */
void js_settings_tick(void);                 /* debounced save — call from app_loop() */
void js_settings_init_js(JSContext *ctx);    /* register the `settings` JS object */

/* C-side getters (safe defaults when a key is missing/wrong type). */
int         js_settings_get_int(const char *key, int def);
bool        js_settings_get_bool(const char *key, bool def);
double      js_settings_get_num(const char *key, double def);
const char *js_settings_get_str(const char *key, const char *def); /* valid until next change */

/* Web API backing. */
const char *js_settings_json(void);                  /* serialize current (static buf) */
bool        js_settings_apply_json(const char *json); /* merge object + save */

#endif /* JS_SETTINGS_H */
