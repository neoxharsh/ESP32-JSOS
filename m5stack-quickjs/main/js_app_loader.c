/*
 * M5Stack QuickJS OS — App Loader
 *
 * Mounts the FAT+WL storage partition (/storage) and boots /storage/main.js.
 * Apps live strictly on /storage (built as a separate storage.bin image).
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "esp_partition.h"
#include "wear_levelling.h"

#include "quickjs.h"

extern JSContext *g_ctx;

#include "js_app_loader.h"
#include "js_display.h"
#include "js_input.h"

static const char *TAG = "app-loader";
static int g_storage_ready = 0;

#define STORAGE_MOUNT_POINT "/storage"
#define DEFAULT_APP_PATH    "/storage/main.js"
#define APPS_DIR            "/storage/apps/"

/* Built-in fallback if /storage/main.js is absent (keeps web/serial reachable). */
static const char *builtin_app = R"(

var x = 160, y = 120, dx = 3, dy = 2;
var colors = [0xF800, 0x07E0, 0x001F, 0xFFE0];
var ci = 0;

function loop() {
    display.clear(0x0000);

    /* Draw border */
    display.fillRect(0, 0, 320, 2, 0x07FF);
    display.fillRect(0, 238, 320, 2, 0x07FF);
    display.fillRect(0, 0, 2, 240, 0x07FF);
    display.fillRect(318, 0, 2, 240, 0x07FF);

    /* Update ball position */
    x += dx;
    y += dy;

    if (x <= 16 || x >= 304) { dx = -dx; ci = (ci + 1) % colors.length; }
    if (y <= 16 || y >= 224) { dy = -dy; ci = (ci + 1) % colors.length; }

    /* Draw ball */
    display.fillCircle(x, y, 14, colors[ci]);

    /* Button feedback */
    if (buttons.isPressed(0)) { display.fillRect(260, 220, 40, 15, 0xF800); }
    else                      { display.fillRect(260, 220, 40, 15, 0x39E4); }

    display.flush();
}

m5stack.setLoop(loop);
)";

/* Initialize FAT+WL storage partition */
void js_storage_init(void) {
    ESP_LOGI(TAG, "Initializing storage...");

    /* Find the 'storage' partition */
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "storage");
    if (!part) {
        ESP_LOGW(TAG, "No 'storage' partition found — using fallback only");
        return;
    }
    ESP_LOGI(TAG, "storage partition: label=%s addr=0x%08lx size=0x%lx",
             part->label, (unsigned long)part->address, (unsigned long)part->size);

    /* Mount FAT filesystem on the storage partition */
    esp_vfs_fat_mount_config_t mount_cfg = {
        .max_files      = 8,
        .format_if_mount_failed = true,
        .allocation_unit_size = 4 * 1024,
    };

    wl_handle_t wl_handle = WL_INVALID_HANDLE;
    esp_err_t err = esp_vfs_fat_spiflash_mount_rw_wl(
        STORAGE_MOUNT_POINT, "storage", &mount_cfg, &wl_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Storage mount failed (%s) — fallback only", esp_err_to_name(err));
        return;
    }

    g_storage_ready = 1;
    mkdir(APPS_DIR, 0755);
    mkdir("/storage/lib", 0755);

    DIR *d = opendir(STORAGE_MOUNT_POINT);
    if (d) {
        struct dirent *e;
        int n = 0;
        while ((e = readdir(d)) != NULL) {
            if (n < 8) ESP_LOGI(TAG, "/storage entry: %s", e->d_name);
            n++;
        }
        closedir(d);
        ESP_LOGI(TAG, "/storage ready (%d root entries)", n);
    }

    if (access(DEFAULT_APP_PATH, F_OK) != 0) {
        ESP_LOGW(TAG, "%s not found — flash storage.bin or upload apps via web/serial", DEFAULT_APP_PATH);
    }
}

int js_storage_is_ready(void) {
    return g_storage_ready;
}

/* Run a JS file from LittleFS (SPIFFS/FAT) */
int js_run_app(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        ESP_LOGE(TAG, "Cannot open app: %s", path);
        return -1;
    }

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (size < 0) { fclose(f); return -1; }
    ESP_LOGI(TAG, "Reading app: %s, size on disk: %ld bytes", path, size);

    char *code = heap_caps_malloc((size_t)size + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!code) code = heap_caps_malloc((size_t)size + 1, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!code) { fclose(f); return -1; }

    size_t read_size = fread(code, 1, (size_t)size, f);
    code[read_size] = '\0';
    fclose(f);

    if (read_size != (size_t)size) {
        ESP_LOGW(TAG, "Warning: read %zu bytes, expected %ld", read_size, size);
    }

    ESP_LOGI(TAG, "Executing app: %s (%zu bytes)", path, read_size);

    /* Execute as a module - use read_size instead of strlen to avoid issues with embedded nulls */
    JSValue ret = JS_Eval(g_ctx, code, read_size, path, JS_EVAL_TYPE_MODULE);
    heap_caps_free(code);

    if (JS_IsException(ret)) {
        ESP_LOGE(TAG, "Error executing %s", path);
        JSValue e = JS_GetException(g_ctx);
        const char *s = JS_ToCString(g_ctx, e);
        if (s) { ESP_LOGE(TAG, "  %s", s); JS_FreeCString(g_ctx, s); }
        JS_FreeValue(g_ctx, e);
        JS_FreeValue(g_ctx, ret);
        return -1;   /* signal failure so callers (runApp / js_app_boot) can react */
    } else {
        JS_FreeValue(g_ctx, ret);
    }

    return 0;
}

/* ---------------- ES6 Module Loader (/storage/lib/ & relative) ---------------- */

static char *normalize_vfs_path(JSContext *ctx, const char *raw) {
    char *copy = strdup(raw);
    if (!copy) return NULL;

    const char *segs[24];
    int n = 0;
    char *save = NULL;
    for (char *tok = strtok_r(copy, "/", &save); tok; tok = strtok_r(NULL, "/", &save)) {
        if (strcmp(tok, ".") == 0 || tok[0] == '\0') continue;
        if (strcmp(tok, "..") == 0) {
            if (n > 1) n--;   /* keep mount root ('storage' or 'sd') */
            continue;
        }
        if (n < 24) segs[n++] = tok;
    }

    size_t total = 2;
    for (int i = 0; i < n; i++) total += strlen(segs[i]) + 1;
    int add_ext = (n > 0 && strchr(segs[n - 1], '.') == NULL);
    if (add_ext) total += 3;

    char *out = js_malloc(ctx, total);
    if (!out) { free(copy); return NULL; }
    out[0] = '\0';
    for (int i = 0; i < n; i++) {
        strcat(out, "/");
        strcat(out, segs[i]);
    }
    if (n == 0) strcpy(out, "/storage");
    if (add_ext) strcat(out, ".js");
    free(copy);
    return out;
}

static char *js_module_normalize(JSContext *ctx, const char *base_name,
                                   const char *name, void *opaque) {
    (void)opaque;
    if (!name || !name[0]) return NULL;

    char raw[384];
    if (name[0] == '/') {
        snprintf(raw, sizeof(raw), "%s", name);
    } else if (name[0] == '.' && (name[1] == '/' || (name[1] == '.' && name[2] == '/'))) {
        char base_dir[256] = "/storage";
        if (base_name && base_name[0] == '/') {
            snprintf(base_dir, sizeof(base_dir), "%s", base_name);
            char *sl = strrchr(base_dir, '/');
            if (sl && sl != base_dir) *sl = '\0';
        }
        snprintf(raw, sizeof(raw), "%s/%s", base_dir, name);
    } else if (strncmp(name, "lib/", 4) == 0) {
        snprintf(raw, sizeof(raw), "/storage/%s", name);
    } else {
        snprintf(raw, sizeof(raw), "/storage/lib/%s", name);
    }
    return normalize_vfs_path(ctx, raw);
}

static JSModuleDef *js_module_loader(JSContext *ctx, const char *module_name, void *opaque) {
    (void)opaque;
    FILE *f = fopen(module_name, "rb");
    const char *actual_path = module_name;
    char sd_fallback[320];
    if (!f && strncmp(module_name, "/storage/lib/", 13) == 0) {
        snprintf(sd_fallback, sizeof(sd_fallback), "/sd/lib/%s", module_name + 13);
        f = fopen(sd_fallback, "rb");
        if (f) actual_path = sd_fallback;
    }
    if (!f) {
        JS_ThrowReferenceError(ctx, "could not load module '%s'", module_name);
        return NULL;
    }

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0) {
        fclose(f);
        JS_ThrowReferenceError(ctx, "invalid size for module '%s'", actual_path);
        return NULL;
    }

    char *code = heap_caps_malloc((size_t)size + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!code) code = heap_caps_malloc((size_t)size + 1, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!code) {
        fclose(f);
        JS_ThrowOutOfMemory(ctx);
        return NULL;
    }
    size_t read_size = fread(code, 1, (size_t)size, f);
    code[read_size] = '\0';
    fclose(f);

    JSValue func_val = JS_Eval(ctx, code, read_size, module_name,
                               JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    heap_caps_free(code);
    if (JS_IsException(func_val)) return NULL;

    JSModuleDef *m = (JSModuleDef *)JS_VALUE_GET_PTR(func_val);
    JSValue meta = JS_GetImportMeta(ctx, m);
    if (!JS_IsException(meta)) {
        JS_DefinePropertyValueStr(ctx, meta, "url", JS_NewString(ctx, actual_path), JS_PROP_C_W_E);
        JS_DefinePropertyValueStr(ctx, meta, "main", JS_FALSE, JS_PROP_C_W_E);
        JS_FreeValue(ctx, meta);
    }
    JS_FreeValue(ctx, func_val);
    ESP_LOGI(TAG, "Loaded module: %s (%zu B)", actual_path, read_size);
    return m;
}

void js_module_loader_init(JSRuntime *rt) {
    JS_SetModuleLoaderFunc(rt, js_module_normalize, js_module_loader, NULL);
    ESP_LOGI(TAG, "ES6 module loader ready (/storage/lib/, relative, /sd/lib/)");
}

/* Boot the default app */
void js_app_boot(void) {
    /* Try to run /storage/main.js first */
    if (js_run_app(DEFAULT_APP_PATH) == 0) {
        ESP_LOGI(TAG, "Booted from %s", DEFAULT_APP_PATH);
        return;
    }

    /* Fall back to built-in demo */
    ESP_LOGW(TAG, "No main.js found — running built-in demo");

    JSValue ret = JS_Eval(g_ctx, builtin_app, strlen(builtin_app),
                          "<builtin>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(ret)) {
        ESP_LOGE(TAG, "Error in built-in app");
        JSValue e = JS_GetException(g_ctx);
        const char *s = JS_ToCString(g_ctx, e);
        if (s) { ESP_LOGE(TAG, "  %s", s); JS_FreeCString(g_ctx, s); }
        JS_FreeValue(g_ctx, e);
    } else {
        JS_FreeValue(g_ctx, ret);
    }
}
