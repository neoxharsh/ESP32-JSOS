#include "js_native.h"
#include "js_display.h"

#include <string.h>
#include "esp_log.h"
#include "esp_dlfcn.h"
#include "esp_elf.h"

static const char *TAG = "js_native";

/* Symbols exported to dynamically loaded native C modules (.elf / .so). */
static const struct esp_elfsym s_native_syms[] = {
    /* QuickJS core API */
    ESP_ELFSYM_EXPORT(JS_NewCFunction2),
    ESP_ELFSYM_EXPORT(JS_SetPropertyStr),
    ESP_ELFSYM_EXPORT(JS_GetPropertyStr),
    ESP_ELFSYM_EXPORT(JS_NewObject),
    ESP_ELFSYM_EXPORT(JS_NewArray),
    ESP_ELFSYM_EXPORT(JS_ToInt32),
    ESP_ELFSYM_EXPORT(JS_ToFloat64),
    ESP_ELFSYM_EXPORT(JS_ToCStringLen2),
    ESP_ELFSYM_EXPORT(JS_FreeCString),
    ESP_ELFSYM_EXPORT(JS_NewString),
    ESP_ELFSYM_EXPORT(JS_ThrowTypeError),
    ESP_ELFSYM_EXPORT(JS_ThrowRangeError),
    ESP_ELFSYM_EXPORT(JS_GetRuntime),
    ESP_ELFSYM_EXPORT(JS_FreeValue),
    ESP_ELFSYM_EXPORT(JS_DupValue),
    ESP_ELFSYM_EXPORT(JS_NewInt32),
    ESP_ELFSYM_EXPORT(JS_NewFloat64),
    ESP_ELFSYM_EXPORT(JS_NewBool),
    ESP_ELFSYM_EXPORT(js_malloc),
    ESP_ELFSYM_EXPORT(js_free),
    ESP_ELFSYM_EXPORT(js_realloc),

    /* Display & framebuffer API */
    ESP_ELFSYM_EXPORT(js_display_framebuffer),
    ESP_ELFSYM_EXPORT(js_display_width),
    ESP_ELFSYM_EXPORT(js_display_height),
    ESP_ELFSYM_EXPORT(js_display_hw_flush),

    ESP_ELFSYM_END
};

static uintptr_t native_sym_resolver(const char *sym_name)
{
    for (size_t i = 0; s_native_syms[i].name != NULL; i++) {
        if (strcmp(sym_name, s_native_syms[i].name) == 0) {
            return (uintptr_t)s_native_syms[i].sym;
        }
    }
    return elf_find_sym_default(sym_name);
}

typedef JSValue (*js_init_module_fn)(JSContext *ctx);

/* loadNative(path) -> module object returned by js_init_module(ctx) */
static JSValue js_load_native(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "loadNative(path) requires a file path");
    }

    const char *path = JS_ToCString(ctx, argv[0]);
    if (!path) {
        return JS_EXCEPTION;
    }

    void *handle = dlopen(path, RTLD_NOW);
    if (!handle) {
        const char *err = dlerror();
        ESP_LOGE(TAG, "dlopen(%s) failed: %s", path, err ? err : "unknown");
        JSValue ex = JS_ThrowTypeError(ctx, "dlopen(%s) failed: %s",
                                       path, err ? err : "unknown");
        JS_FreeCString(ctx, path);
        return ex;
    }

    js_init_module_fn init_fn = (js_init_module_fn)dlsym(handle, "js_init_module");
    if (!init_fn) {
        const char *err = dlerror();
        ESP_LOGE(TAG, "dlsym(js_init_module) failed in %s: %s",
                 path, err ? err : "not found");
        dlclose(handle);
        JSValue ex = JS_ThrowTypeError(ctx, "js_init_module not found in %s", path);
        JS_FreeCString(ctx, path);
        return ex;
    }

    ESP_LOGI(TAG, "Loaded native module: %s", path);
    JS_FreeCString(ctx, path);

    return init_fn(ctx);
}

void js_native_init(JSContext *ctx)
{
    elf_set_symbol_resolver(native_sym_resolver);

    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "loadNative",
                      JS_NewCFunction(ctx, js_load_native, "loadNative", 1));
    JS_FreeValue(ctx, global);

    ESP_LOGI(TAG, "Native ELF module loader initialized (loadNative)");
}
