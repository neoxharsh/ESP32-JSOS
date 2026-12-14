/*
 * M5Stack QuickJS OS — JS filesystem helpers (js_fs)
 *
 * Small file API for apps (caching, logs, recordings). Paths:
 *   "weather.json"      -> /storage/weather.json   (default root)
 *   "/storage/x.txt"    -> absolute, used as-is
 *   "/sd/x.txt"         -> SD card (must be mounted via sd.mount())
 */
#ifndef JS_FS_H
#define JS_FS_H

#include "quickjs.h"

void js_fs_init_js(JSContext *ctx);

#endif /* JS_FS_H */
