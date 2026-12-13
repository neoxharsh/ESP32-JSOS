#pragma once

#include "quickjs.h"

/* Initialize LittleFS storage partition */
void js_storage_init(void);
int js_storage_is_ready(void);

/* Boot the default app (main.js from LittleFS, or fall back to built-in) */
void js_app_boot(void);

/* Run a JS file from LittleFS by path */
int js_run_app(const char *path);

/* Register ES module loader (/storage/lib/, relative ./, /sd/) on QuickJS runtime */
void js_module_loader_init(JSRuntime *rt);
