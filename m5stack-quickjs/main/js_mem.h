/*
 * M5Stack QuickJS OS — Memory manager (PSRAM-backed QuickJS heap)
 *
 * The M5Stack Fire's PSRAM is only reachable via heap_caps_malloc(...,
 * MALLOC_CAP_SPIRAM) (the build uses CONFIG_SPIRAM_USE_CAPS_ALLOC, so
 * plain malloc() stays in internal RAM). This module gives QuickJS a
 * PSRAM-first allocator so the JS heap lives in external RAM instead of
 * the ~250 KB of internal SRAM:
 *
 *   - js_mem_quickjs_malloc_funcs — JSMallocFunctions for JS_NewRuntime2():
 *     PSRAM-first, internal-RAM fallback.
 *   - js_mem_init() — logs the memory map at boot (call once from
 *     app_main before services start).
 *   - js_mem_info() — backing for m5stack.memInfo() (heap statistics).
 *
 * Bank switching (esp_himem) for >4 MB PSRAM is intentionally not used —
 * see the note in js_mem.c and PROJECT_TRANSFER_FINAL.md §8.
 */

#ifndef JS_MEM_H
#define JS_MEM_H

#include "quickjs.h"

/* JSMallocFunctions for JS_NewRuntime2(): PSRAM-first, internal fallback. */
extern const JSMallocFunctions js_mem_quickjs_malloc_funcs;

/* Log the memory map at boot. Call once from app_main, before services
 * that use flash/PSRAM start. */
void js_mem_init(void);

/* m5stack.memInfo() — JS object with PSRAM / internal heap stats. */
JSValue js_mem_info(JSContext *ctx);

#endif /* JS_MEM_H */
