/*
 * M5Stack QuickJS OS — Memory manager (see js_mem.h)
 *
 * Puts the QuickJS heap on the Fire's PSRAM instead of internal SRAM:
 * the runtime is created with JS_NewRuntime2() and a PSRAM-first
 * allocator below. Allocations prefer external PSRAM
 * (heap_caps MALLOC_CAP_SPIRAM) and fall back to internal RAM only when
 * PSRAM is exhausted.
 *
 * NOTE — bank switching (esp_himem, >4 MiB PSRAM) is deliberately NOT
 * used here, on purpose:
 *  - This Fire unit's PSRAM chip is detected as 4 MB ("Found 4MB PSRAM
 *    device" in the boot log), so there is nothing beyond the 4 MB
 *    window to switch in.
 *  - ESP-IDF v5.3 has a bug in the bank-switch reservation:
 *    esp_psram.c shrinks regions_to_heap[].size (used only for the
 *    "Adding pool of ..." log line) but NOT .vaddr_end, and the PSRAM
 *    heap is registered with vaddr_end. The heap therefore spans the
 *    full 4 MB *including* the himem window — any esp_himem_map()
 *    overwrites live heap metadata. A boot-time himem self-test built
 *    on the assumption that the reservation worked corrupted the heap
 *    and crash-looped the device (tlsf insert_free_block assert during
 *    JS_NewContext). Do not re-enable without fixing that IDF issue
 *    first (see PROJECT_TRANSFER_FINAL.md §8).
 */

#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"

#include "js_mem.h"

static const char *TAG = "js-mem";

/* ------------------------------------------------------------------ */
/* QuickJS allocator: PSRAM first, internal RAM fallback              */
/* ------------------------------------------------------------------ */

static void *js_mem_malloc(JSMallocState *s, size_t size)
{
    (void)s;
    if (size == 0) {
        size = 1; /* keep zero-length allocations valid (malloc(0) semantics) */
    }
    void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (!p) {
        p = malloc(size); /* PSRAM exhausted — fall back to internal RAM */
    }
    return p;
}

static void js_mem_free(JSMallocState *s, void *ptr)
{
    (void)s;
    /* heap_caps_free() routes to whichever heap owns the pointer
     * (internal or PSRAM); NULL-safe. */
    heap_caps_free(ptr);
}

static void *js_mem_realloc(JSMallocState *s, void *ptr, size_t size)
{
    (void)s;
    if (size == 0) {
        heap_caps_free(ptr);
        return NULL;
    }
    /* Prefer PSRAM. heap_caps_realloc() leaves the original block intact
     * on failure, so returning NULL here is safe (QuickJS throws OOM and
     * the caller keeps/cleans up the original). The internal-RAM fallback
     * must also go through heap_caps_realloc(): plain realloc() cannot
     * safely resize or move an external-RAM pointer. With
     * MALLOC_CAP_INTERNAL the call either resizes the block in place (if
     * ptr was an internal fallback allocation) or migrates it from PSRAM
     * to internal RAM; on failure the original is preserved. */
    void *p = heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM);
    if (!p) {
        p = heap_caps_realloc(ptr, size, MALLOC_CAP_INTERNAL);
    }
    return p;
}

static size_t js_mem_usable_size(const void *ptr)
{
    return heap_caps_get_allocated_size((void *)ptr);
}

const JSMallocFunctions js_mem_quickjs_malloc_funcs = {
    .js_malloc             = js_mem_malloc,
    .js_free               = js_mem_free,
    .js_realloc            = js_mem_realloc,
    .js_malloc_usable_size = js_mem_usable_size,
};

/* ------------------------------------------------------------------ */
/* Boot-time memory map                                               */
/* ------------------------------------------------------------------ */

void js_mem_init(void)
{
    ESP_LOGI(TAG, "==== memory map ====");

    if (esp_psram_is_initialized()) {
        ESP_LOGI(TAG, "PSRAM: %u bytes physical (fully mapped, no bank switching)",
                 (unsigned)esp_psram_get_size());
        ESP_LOGI(TAG, "PSRAM heap: %u total, %u free, %u min-free",
                 (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
    } else {
        ESP_LOGW(TAG, "PSRAM is NOT initialized — JS heap limited to internal RAM!");
    }

    ESP_LOGI(TAG, "internal RAM: %u total, %u free",
             (unsigned)heap_caps_get_total_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    ESP_LOGI(TAG, "====================");
}

/* ------------------------------------------------------------------ */
/* m5stack.memInfo() JS binding                                       */
/* ------------------------------------------------------------------ */

JSValue js_mem_info(JSContext *ctx)
{
    JSValue info = JS_NewObject(ctx);

#define SET_STAT(name, expr) \
    JS_SetPropertyStr(ctx, info, name, JS_NewInt32(ctx, (int32_t)(expr)))

    SET_STAT("psramTotal",       esp_psram_is_initialized() ? esp_psram_get_size() : 0);
    SET_STAT("psramHeapTotal",   heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
    SET_STAT("psramHeapFree",    heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    SET_STAT("psramHeapMinFree", heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
    SET_STAT("internalTotal",    heap_caps_get_total_size(MALLOC_CAP_INTERNAL));
    SET_STAT("internalFree",     heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

#undef SET_STAT

    return info;
}
