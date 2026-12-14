#pragma once

#include "quickjs.h"

/* Initialize the native ELF module loader and register loadNative() on globalThis */
void js_native_init(JSContext *ctx);
