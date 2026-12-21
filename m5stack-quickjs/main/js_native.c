#include "js_native.h"
#include "js_app_loader.h"
#include "js_audio.h"
#include "js_ble.h"
#include "js_display.h"
#include "js_i2c.h"
#include "js_image.h"
#include "js_imu.h"
#include "js_input.h"
#include "js_logbuf.h"
#include "js_mag.h"
#include "js_mdns.h"
#include "js_mem.h"
#include "js_neopixel.h"
#include "js_ota.h"
#include "js_power.h"
#include "js_repl.h"
#include "js_service.h"
#include "js_settings.h"
#include "js_temp.h"
#include "js_time.h"
#include "js_timer.h"
#include "js_watchdog.h"
#include "js_wifi.h"
#include "js_csi.h"

#include <math.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_dlfcn.h"
#include "esp_elf.h"

static const char *TAG = "js_native";

/* Symbols exported to dynamically loaded native C modules (.elf / .so). */
static const struct esp_elfsym s_native_syms[] = {
    /* QuickJS core API */
    ESP_ELFSYM_EXPORT(JS_NewCFunction2),
    ESP_ELFSYM_EXPORT(JS_SetPropertyStr),
    ESP_ELFSYM_EXPORT(JS_GetPropertyStr),
    ESP_ELFSYM_EXPORT(JS_SetPropertyUint32),
    ESP_ELFSYM_EXPORT(JS_GetPropertyUint32),
    ESP_ELFSYM_EXPORT(JS_HasProperty),
    ESP_ELFSYM_EXPORT(JS_DeleteProperty),
    ESP_ELFSYM_EXPORT(JS_NewObject),
    ESP_ELFSYM_EXPORT(JS_NewArray),
    ESP_ELFSYM_EXPORT(JS_IsArray),
    ESP_ELFSYM_EXPORT(JS_ToInt32),
    ESP_ELFSYM_EXPORT(JS_ToInt64),
    ESP_ELFSYM_EXPORT(JS_ToFloat64),
    ESP_ELFSYM_EXPORT(JS_ToBool),
    ESP_ELFSYM_EXPORT(JS_ToCStringLen2),
    ESP_ELFSYM_EXPORT(JS_FreeCString),
    ESP_ELFSYM_EXPORT(JS_NewString),
    ESP_ELFSYM_EXPORT(JS_NewStringLen),
    ESP_ELFSYM_EXPORT(JS_NewArrayBufferCopy),
    ESP_ELFSYM_EXPORT(JS_GetArrayBuffer),
    ESP_ELFSYM_EXPORT(JS_GetTypedArrayBuffer),
    ESP_ELFSYM_EXPORT(JS_Call),
    ESP_ELFSYM_EXPORT(JS_GetGlobalObject),
    ESP_ELFSYM_EXPORT(JS_GetException),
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

    /* Display & image API */
    ESP_ELFSYM_EXPORT(js_display_framebuffer),
    ESP_ELFSYM_EXPORT(js_display_width),
    ESP_ELFSYM_EXPORT(js_display_height),
    ESP_ELFSYM_EXPORT(js_display_hw_flush),
    ESP_ELFSYM_EXPORT(js_display_hw_flush_rect),
    ESP_ELFSYM_EXPORT(js_display_backlight_on),
    ESP_ELFSYM_EXPORT(js_display_bus_release),
    ESP_ELFSYM_EXPORT(js_display_bus_reinit),
    ESP_ELFSYM_EXPORT(js_display_bus_is_active),
    ESP_ELFSYM_EXPORT(js_display_draw_image),

    /* Buttons / Input */
    ESP_ELFSYM_EXPORT(js_button_state),
    ESP_ELFSYM_EXPORT(js_button_was_pressed),
    ESP_ELFSYM_EXPORT(js_button_was_released),

    /* I2C / IMU / Mag / Temp / Power */
    ESP_ELFSYM_EXPORT(js_i2c_read_regs),
    ESP_ELFSYM_EXPORT(js_i2c_write_reg),
    ESP_ELFSYM_EXPORT(js_i2c_write_burst),
    ESP_ELFSYM_EXPORT(js_imu_setup_raw),
    ESP_ELFSYM_EXPORT(js_imu_read_raw),
    ESP_ELFSYM_EXPORT(js_mag_read_raw),
    ESP_ELFSYM_EXPORT(js_temp_read_c),
    ESP_ELFSYM_EXPORT(js_power_battery_level),
    ESP_ELFSYM_EXPORT(js_power_charging),

    /* NeoPixel & Audio */
    ESP_ELFSYM_EXPORT(js_np_web_set),
    ESP_ELFSYM_EXPORT(js_np_web_off),
    ESP_ELFSYM_EXPORT(js_np_set_pixel_raw),
    ESP_ELFSYM_EXPORT(js_np_fill_raw),
    ESP_ELFSYM_EXPORT(js_np_show_raw),
    ESP_ELFSYM_EXPORT(js_audio_web_tone),
    ESP_ELFSYM_EXPORT(js_audio_stop_raw),
    ESP_ELFSYM_EXPORT(js_audio_mic_read_raw),

    /* BLE */
    ESP_ELFSYM_EXPORT(js_ble_connected),
    ESP_ELFSYM_EXPORT(js_ble_gatt_ready),
    ESP_ELFSYM_EXPORT(js_ble_write_raw),

    /* Wi-Fi / CSI / mDNS / Time / Settings */
    ESP_ELFSYM_EXPORT(js_wifi_connect_now),
    ESP_ELFSYM_EXPORT(js_wifi_sta_info),
    ESP_ELFSYM_EXPORT(js_wifi_get_ip),
    ESP_ELFSYM_EXPORT(js_csi_start_raw),
    ESP_ELFSYM_EXPORT(js_csi_stop_raw),
    ESP_ELFSYM_EXPORT(js_csi_is_active_raw),
    ESP_ELFSYM_EXPORT(js_csi_count_raw),
    ESP_ELFSYM_EXPORT(js_csi_pop_amps_raw),
    ESP_ELFSYM_EXPORT(js_mdns_update_ip),
    ESP_ELFSYM_EXPORT(js_time_set_tz_minutes),
    ESP_ELFSYM_EXPORT(js_time_sync_core),
    ESP_ELFSYM_EXPORT(js_settings_get_int),
    ESP_ELFSYM_EXPORT(js_settings_get_bool),
    ESP_ELFSYM_EXPORT(js_settings_get_num),
    ESP_ELFSYM_EXPORT(js_settings_get_str),
    ESP_ELFSYM_EXPORT(js_settings_json),
    ESP_ELFSYM_EXPORT(js_settings_apply_json),

    /* System / Storage / Watchdog / Log / Mem / OTA / REPL */
    ESP_ELFSYM_EXPORT(js_storage_is_ready),
    ESP_ELFSYM_EXPORT(js_run_app),
    ESP_ELFSYM_EXPORT(js_watchdog_beat),
    ESP_ELFSYM_EXPORT(js_logbuf_count),
    ESP_ELFSYM_EXPORT(js_logbuf_get),
    ESP_ELFSYM_EXPORT(js_mem_info),
    ESP_ELFSYM_EXPORT(js_ota_begin),
    ESP_ELFSYM_EXPORT(js_ota_write),
    ESP_ELFSYM_EXPORT(js_ota_finish),
    ESP_ELFSYM_EXPORT(js_ota_abort),
    ESP_ELFSYM_EXPORT(js_ota_current_partition),
    ESP_ELFSYM_EXPORT(js_ota_next_partition),
    ESP_ELFSYM_EXPORT(js_ota_running_size),
    ESP_ELFSYM_EXPORT(js_ota_read_at),
    ESP_ELFSYM_EXPORT(js_repl_eval_sync),
    ESP_ELFSYM_EXPORT(js_timer_active_count),
    ESP_ELFSYM_EXPORT(js_timer_clear),
    ESP_ELFSYM_EXPORT(js_service_start_by_name),
    ESP_ELFSYM_EXPORT(js_service_stop_by_name),
    ESP_ELFSYM_EXPORT(js_service_set_enabled),
    ESP_ELFSYM_EXPORT(js_service_is_enabled),
    ESP_ELFSYM_EXPORT(js_service_count),

    /* Timing / RTOS / Math */
    ESP_ELFSYM_EXPORT(esp_timer_get_time),
    ESP_ELFSYM_EXPORT(vTaskDelay),
    ESP_ELFSYM_EXPORT(sinf),
    ESP_ELFSYM_EXPORT(cosf),
    ESP_ELFSYM_EXPORT(tanf),
    ESP_ELFSYM_EXPORT(atan2f),
    ESP_ELFSYM_EXPORT(sqrtf),
    ESP_ELFSYM_EXPORT(fabsf),
    ESP_ELFSYM_EXPORT(roundf),
    ESP_ELFSYM_EXPORT(floorf),
    ESP_ELFSYM_EXPORT(ceilf),
    ESP_ELFSYM_EXPORT(powf),
    ESP_ELFSYM_EXPORT(logf),
    ESP_ELFSYM_EXPORT(expf),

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
