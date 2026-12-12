/*
 * M5Stack QuickJS OS — App Loader
 *
 * Loads JavaScript files from LittleFS storage partition and executes them.
 * On boot, looks for /apps/main.js; if not found, runs a built-in demo.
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
#include "esp_vfs_fat.h"
#include "esp_partition.h"
#include "wear_levelling.h"

#include "quickjs.h"
#include "js_embedded.h"

extern JSContext *g_ctx;

#include "js_app_loader.h"
#include "js_display.h"
#include "js_input.h"

static const char *TAG = "app-loader";
static int g_storage_ready = 0;

#define STORAGE_MOUNT_POINT "/storage"
#define DEFAULT_APP_PATH    "/storage/main.js"
#define APPS_DIR            "/storage/apps/"

/* Helper to write embedded files to storage */
static void js_deploy_embedded_apps(void) {
    ESP_LOGI(TAG, "Deploying embedded JS apps to storage...");
    for (size_t i = 0; i < embedded_apps_count; i++) {
        const embedded_app_t *app = &embedded_apps[i];
        char path[96];
        
        /* Put main.js in root, others in /apps/ */
        if (strcmp(app->filename, "main.js") == 0) {
            snprintf(path, sizeof(path), "/storage/%s", app->filename);
        } else {
            snprintf(path, sizeof(path), "/storage/apps/%s", app->filename);
        }

        FILE *f = fopen(path, "wb");
        if (!f) {
            ESP_LOGE(TAG, "Failed to open %s for deployment (errno=%d: %s)", path, errno, strerror(errno));
            continue;
        }
        size_t written = fwrite(app->content, 1, app->size, f);
        if (written != app->size) {
            ESP_LOGE(TAG, "Short write to %s: %zu of %zu bytes (errno=%d)", path, written, app->size, errno);
        }
        fclose(f);
        ESP_LOGI(TAG, "Deployed: %s (%zu bytes)", path, app->size);
    }
}

/* Deploy only the embedded apps whose target file is missing from storage.
 * This lets newly added firmware apps appear on existing volumes without
 * touching user-uploaded files (unlike js_deploy_embedded_apps, which
 * overwrites everything). */
static void js_deploy_missing_apps(void) {
    for (size_t i = 0; i < embedded_apps_count; i++) {
        const embedded_app_t *app = &embedded_apps[i];
        char path[96];

        if (strcmp(app->filename, "main.js") == 0) {
            snprintf(path, sizeof(path), "/storage/%s", app->filename);
        } else {
            snprintf(path, sizeof(path), "/storage/apps/%s", app->filename);
        }
        if (access(path, F_OK) == 0) continue;   /* already present — keep it */

        FILE *f = fopen(path, "wb");
        if (!f) {
            ESP_LOGE(TAG, "Failed to open %s for deployment (errno=%d: %s)", path, errno, strerror(errno));
            continue;
        }
        size_t written = fwrite(app->content, 1, app->size, f);
        fclose(f);
        if (written != app->size) {
            ESP_LOGE(TAG, "Short write to %s: %zu of %zu bytes", path, written, app->size);
        } else {
            ESP_LOGI(TAG, "Deployed (was missing): %s (%zu bytes)", path, app->size);
        }
    }
}

/* Built-in fallback app if no filesystem is available */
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

/* Is the boot app present and plausible (exists, >= 1000 bytes)? */
static bool js_storage_boot_app_valid(void) {
    struct stat st;
    if (access(DEFAULT_APP_PATH, F_OK) != 0) return false;
    if (stat(DEFAULT_APP_PATH, &st) != 0) return false;
    return st.st_size >= 1000;
}

/* SELF-HEAL: unmount, erase the whole storage partition (in chunks, yielding
 * to the idle task between chunks so the task WDT stays happy), remount
 * (format_if_mount_failed formats the now-blank partition) and redeploy the
 * embedded apps. Uses the firmware's own flash path — no host needed. */
static bool js_storage_nuke_and_redeploy(const esp_partition_t *part,
                                         wl_handle_t *wl_handle,
                                         const esp_vfs_fat_mount_config_t *mount_cfg) {
    ESP_LOGW(TAG, "Self-heal: unmounting + erasing storage partition (0x%lx bytes)...",
             (unsigned long)part->size);

    esp_vfs_fat_spiflash_unmount_rw_wl(STORAGE_MOUNT_POINT, *wl_handle);

    const size_t CHUNK = 64 * 1024;
    for (size_t off = 0; off < part->size; off += CHUNK) {
        size_t len = (part->size - off < CHUNK) ? (part->size - off) : CHUNK;
        esp_err_t e = esp_partition_erase_range(part, off, len);
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "Self-heal: erase failed at +0x%zx (%s)", off, esp_err_to_name(e));
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(1));  /* let the idle task run */
    }
    ESP_LOGI(TAG, "Self-heal: partition erased — remounting (formatting)...");

    *wl_handle = WL_INVALID_HANDLE;
    esp_err_t err = esp_vfs_fat_spiflash_mount_rw_wl(
        STORAGE_MOUNT_POINT, "storage", mount_cfg, wl_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Self-heal: remount failed (%s)", esp_err_to_name(err));
        return false;
    }

    mkdir(APPS_DIR, 0755);
    js_deploy_embedded_apps();
    return true;
}

/* Initialize LittleFS (SPIFFS/FAT) storage */
void js_storage_init(void) {
    ESP_LOGI(TAG, "Initializing storage...");

    /* Find the 'storage' partition */
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "storage");
    if (!part) {
        ESP_LOGW(TAG, "No 'storage' partition found — using built-in app only");
        return;
    }
    ESP_LOGI(TAG, "storage partition: label=%s addr=0x%08lx size=0x%lx",
             part->label, (unsigned long)part->address, (unsigned long)part->size);

    /* DIAG: raw read of the first 32 bytes straight from flash (bypasses WL/FAT) */
    {
        uint8_t raw[32] = {0};
        esp_err_t rerr = esp_partition_read(part, 0, raw, sizeof(raw));
        int allff = 1;
        for (int i = 0; i < 32; i++) if (raw[i] != 0xFF) allff = 0;
        ESP_LOGI(TAG, "DIAG raw partition read: err=%d all-0xFF=%d first16=%02x %02x %02x %02x %02x %02x %02x %02x",
                 rerr, allff, raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], raw[7]);
    }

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
        ESP_LOGW(TAG, "Storage mount failed (%s) — trying self-heal...", esp_err_to_name(err));
        if (!js_storage_nuke_and_redeploy(part, &wl_handle, &mount_cfg)) {
            ESP_LOGW(TAG, "Storage unusable — built-in app only");
            return;
        }
    }

    g_storage_ready = 1;

    /* DIAG: list what the mounted volume contains (capped) */
    {
        DIR *d = opendir(STORAGE_MOUNT_POINT);
        if (d) {
            struct dirent *e;
            int n = 0, shown = 0;
            while ((e = readdir(d)) != NULL) {
                if (shown < 8) {
                    ESP_LOGI(TAG, "DIAG /storage entry: %s", e->d_name);
                    shown++;
                }
                n++;
            }
            closedir(d);
            ESP_LOGI(TAG, "DIAG /storage has %d entries", n);
        } else {
            ESP_LOGE(TAG, "DIAG opendir(%s) failed: errno=%d (%s)", STORAGE_MOUNT_POINT, errno, strerror(errno));
        }
    }

    /* Create apps directory if it doesn't exist */
    mkdir(APPS_DIR, 0755);

    /* Check if we need to deploy embedded apps (force deployment if main.js is small or missing) */
    if (access(DEFAULT_APP_PATH, F_OK) != 0) {
        js_deploy_embedded_apps();
    } else {
        // Verify the size of main.js to detect corrupted uploads from previous sessions
        struct stat st;
        if (stat(DEFAULT_APP_PATH, &st) == 0) {
            if (st.st_size < 1000) { // main.js (the menu) should be >2 KB; <1 KB = truncated upload
                ESP_LOGW(TAG, "Detected corrupted or truncated main.js (%ld bytes), redeploying...", st.st_size);
                js_deploy_embedded_apps();
            }
        }
        /* Self-complete: deploy any embedded apps missing from an existing
         * volume (new firmware apps appear without a storage wipe). */
        js_deploy_missing_apps();
    }

    /* SELF-HEAL: if the boot app is still missing/invalid after a deploy,
     * the volume itself is corrupt (e.g. partially erased flash) — wipe the
     * partition through the firmware's own flash path and start over. */
    if (!js_storage_boot_app_valid()) {
        ESP_LOGW(TAG, "Boot app invalid after deploy — volume corrupt, self-healing...");
        if (!js_storage_nuke_and_redeploy(part, &wl_handle, &mount_cfg)
            || !js_storage_boot_app_valid()) {
            ESP_LOGE(TAG, "Self-heal FAILED — built-in app only");
        } else {
            ESP_LOGI(TAG, "Self-heal OK — fresh volume deployed");
        }
    }

    ESP_LOGI(TAG, "Storage mounted at %s", STORAGE_MOUNT_POINT);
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

    ESP_LOGI(TAG, "Reading app: %s, size on disk: %ld bytes", path, size);

    char *code = malloc(size + 1);
    if (!code) { fclose(f); return -1; }

    size_t read_size = fread(code, 1, size, f);
    code[read_size] = '\0';
    fclose(f);

    if (read_size != (size_t)size) {
        ESP_LOGW(TAG, "Warning: read %zu bytes, expected %ld", read_size, size);
    }

    ESP_LOGI(TAG, "Executing app: %s (%zu bytes)", path, read_size);

    /* Execute as a module - use read_size instead of strlen to avoid issues with embedded nulls */
    JSValue ret = JS_Eval(g_ctx, code, read_size, path, JS_EVAL_TYPE_MODULE);
    free(code);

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
