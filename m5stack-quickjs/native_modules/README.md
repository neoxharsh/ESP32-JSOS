# Dynamic Native C Modules (`loadNative`)

M5OS includes `espressif/elf_loader` (`main/js_native.c`, `main/js_native.h`) so compiled Xtensa `.elf` shared modules stored in `/storage/lib/` (or `/storage/`) can be dynamically loaded at runtime from JavaScript without rebuilding or reflashing the base firmware.

```js
var mod = loadNative("lib/hb_car.elf"); // elf_loader resolves relative to /storage/
```

---

## 1. Toolchain, Headers & Constraints

### Included Headers
All firmware headers (`quickjs.h`, `compat.h`, and every `js_*.h` header) are mirrored in [`include/`](include/) so native modules can `#include` them directly:

```bash
./build_module.sh my_module.c
```

`build_module.sh` compiles with:
```text
xtensa-esp32-elf-gcc -mlongcalls -fno-common -fPIC -O2 -shared -nostdlib -e js_init_module -I./include
```

Upload to `/storage/lib/` on the device:
```bash
curl -sS --data-binary @my_module.elf "http://m5fire.local/api/upload?path=lib&name=my_module.elf"
```

### Xtensa LX6 & Relocation Rules
1. **Use `float`, avoid `double`:** ESP32 Xtensa LX6 has a single-precision hardware FPU, not a double-precision FPU. Using `double` literals (e.g. `0.5` instead of `0.5f`) or `(double)` casts emits `__floatsidf`, `__truncdfsf2`, or `__adddf3` soft-float helpers that are **not** linked into `-nostdlib` ELF modules.
2. **Avoid runtime `float` division (`a / b`):** Hardware `float` division is not a single Xtensa instruction and emits `__divsf3`. Replace runtime `float` division with multiplication by precomputed constants (e.g. `INV_SPAN = 1.0f / 30.0f`, `x * 0.001f`).
3. **Check undefined symbols before uploading:**
   ```bash
   xtensa-esp32-elf-nm -u my_module.elf
   ```
   Every `U` symbol must appear in either the explicit table below or the ESP-IDF / `libc` symbol tables (`CONFIG_ELF_LOADER_ESPIDF_SYMBOLS=y`, `CONFIG_ELF_LOADER_LIBC_SYMBOLS=y`).
4. **Paths in `loadNative(path)`:** `espressif/elf_loader` prepends `CONFIG_ELF_FILE_SYSTEM_BASE_PATH` (`/storage/`). Always pass `"lib/my_module.elf"`, **not** `"/storage/lib/my_module.elf"`.
5. **Entry point:** Every module must implement:
   ```c
   JSValue js_init_module(JSContext *ctx);
   ```

---

## 2. Exported Firmware Symbols (`main/js_native.c`)

`native_sym_resolver()` checks `s_native_syms[]` first, then falls back to `elf_find_sym_default()` (which resolves `libc` and ESP-IDF symbols).

### 2.1 QuickJS Core API (`include/quickjs.h`)

| Symbol | Purpose |
| --- | --- |
| `JS_NewCFunction2` | Wrap a C function (`JSCFunction *`) as a JS callable |
| `JS_NewObject`, `JS_NewArray` | Create empty JS objects and arrays |
| `JS_IsArray` | Check whether a `JSValue` is an array (`1` / `0`) |
| `JS_SetPropertyStr`, `JS_GetPropertyStr` | Set / get named object properties |
| `JS_SetPropertyUint32`, `JS_GetPropertyUint32` | Set / get indexed array elements |
| `JS_HasProperty`, `JS_DeleteProperty` | Check or delete a property by `JSAtom` |
| `JS_ToInt32`, `JS_ToInt64`, `JS_ToFloat64`, `JS_ToBool` | Convert `JSValue` arguments to C primitives |
| `JS_ToCStringLen2`, `JS_FreeCString` | Extract and release UTF-8 C strings |
| `JS_NewString`, `JS_NewStringLen` | Construct JS strings |
| `JS_NewInt32`, `JS_NewFloat64`, `JS_NewBool` | Construct primitive `JSValue`s |
| `JS_NewArrayBufferCopy` | Allocate an `ArrayBuffer` copying bytes from C |
| `JS_GetArrayBuffer`, `JS_GetTypedArrayBuffer` | Zero-copy access to `ArrayBuffer` / `TypedArray` backing memory |
| `JS_Call` | Invoke a JS callback function from C |
| `JS_GetGlobalObject`, `JS_GetRuntime` | Access global scope and `JSRuntime *` |
| `JS_GetException`, `JS_ThrowTypeError`, `JS_ThrowRangeError` | Inspect or throw JS exceptions |
| `JS_FreeValue`, `JS_DupValue` | Reference-count management for `JSValue` |
| `js_malloc`, `js_free`, `js_realloc` | QuickJS runtime heap allocator |

*(Note: `JS_NewInt64` and `JS_ToUint32` are `static inline` in `quickjs.h` and compile directly into your module.)*

### 2.2 Display & Image (`include/js_display.h`, `include/js_image.h`)

| Symbol | Signature & Description |
| --- | --- |
| `js_display_framebuffer` | `uint16_t *js_display_framebuffer(void)` — Direct pointer to `320x240` native-endian RGB565 PSRAM framebuffer (`g_fb`) |
| `js_display_width` | `int js_display_width(void)` — Returns `320` |
| `js_display_height` | `int js_display_height(void)` — Returns `240` |
| `js_display_hw_flush` | `void js_display_hw_flush(void)` — Byte-swaps (32-bit PSRAM copy) & DMA-flushes `g_fb` to the ILI9342C LCD over SPI |
| `js_display_hw_flush_rect` | `void js_display_hw_flush_rect(int x, int y, int w, int h)` — Byte-swaps & DMA-flushes only the `[x..x+w-1, y..y+h-1]` rectangle for high-FPS updates |
| `js_display_backlight_on` | `void js_display_backlight_on(void)` — Enable LCD backlight (GPIO 32) |
| `js_display_bus_release` | `void js_display_bus_release(void)` — Release SPI2 LCD bus (e.g. before microSD mount) |
| `js_display_bus_reinit` | `void js_display_bus_reinit(void)` — Re-acquire SPI2 LCD bus after microSD access |
| `js_display_bus_is_active` | `bool js_display_bus_is_active(void)` — Check whether LCD owns SPI2 |
| `js_display_draw_image` | `JSValue js_display_draw_image(JSContext *, JSValueConst, int, JSValueConst *)` — Decode & blit JPEG/PNG/BMP/GIF |

### 2.3 Buttons / Input (`include/js_input.h`)

| Symbol | Signature & Description |
| --- | --- |
| `js_button_state` | `int js_button_state(int key_id)` — Live pressed state (`0=A`, `1=B`, `2=C`) |
| `js_button_was_pressed` | `int js_button_was_pressed(int key_id)` — Rising edge press |
| `js_button_was_released` | `int js_button_was_released(int key_id)` — Falling edge release |

### 2.4 Sensors, I2C & Power (`include/js_i2c.h`, `include/js_imu.h`, `include/js_mag.h`, `include/js_temp.h`, `include/js_power.h`)

| Symbol | Signature & Description |
| --- | --- |
| `js_i2c_read_regs` | `esp_err_t js_i2c_read_regs(uint16_t addr, uint8_t reg, uint8_t *buf, size_t len)` — Read I2C device registers |
| `js_i2c_write_reg` | `esp_err_t js_i2c_write_reg(uint16_t addr, uint8_t reg, uint8_t val)` — Write single I2C register |
| `js_i2c_write_burst` | `esp_err_t js_i2c_write_burst(uint16_t addr, uint8_t reg, const uint8_t *data, size_t len)` — Burst-write I2C bytes |
| `js_imu_setup_raw` | `bool js_imu_setup_raw(int addr)` — Initialize IMU (`0` = auto-detect SH200Q `0x6C` / MPU `0x68..0x69`) |
| `js_imu_read_raw` | `bool js_imu_read_raw(float *ax, float *ay, float *az, float *gx, float *gy, float *gz, float *temp)` — Read 6-axis IMU (`g`, `deg/s`, `C`); any output pointer may be `NULL` |
| `js_mag_read_raw` | `bool js_mag_read_raw(int16_t *x, int16_t *y, int16_t *z)` — Read BMM150 magnetometer raw counts |
| `js_temp_read_c` | `float js_temp_read_c(void)` — Internal ESP32 temperature sensor in Celsius (`NAN` on error) |
| `js_power_battery_level` | `int js_power_battery_level(void)` — IP5306 battery percentage (`0..100`, or `-1` on error) |
| `js_power_charging` | `bool js_power_charging(void)` — True if IP5306 reports active charging |

### 2.5 NeoPixel & Audio (`include/js_neopixel.h`, `include/js_audio.h`)

| Symbol | Signature & Description |
| --- | --- |
| `js_np_web_set` | `bool js_np_web_set(int r, int g, int b)` — Lazy-init M5Stack Fire side bars (GPIO 15, 10 LEDs), fill RGB, and show |
| `js_np_web_off` | `bool js_np_web_off(void)` — Turn off side LED bars |
| `js_np_set_pixel_raw` | `bool js_np_set_pixel_raw(int idx, int r, int g, int b)` — Set single pixel `idx` in active strip buffer |
| `js_np_fill_raw` | `bool js_np_fill_raw(int r, int g, int b)` — Fill active strip buffer with RGB |
| `js_np_show_raw` | `bool js_np_show_raw(void)` — Transmit strip buffer over RMT hardware |
| `js_audio_web_tone` | `bool js_audio_web_tone(int freq, int ms)` — Play DAC speaker tone (`freq` Hz for `ms` ms) |
| `js_audio_stop_raw` | `void js_audio_stop_raw(void)` — Stop active tone or WAV playback |
| `js_audio_mic_read_raw` | `int js_audio_mic_read_raw(void)` — Read raw 12-bit microphone ADC sample (`GPIO34`, or `-1` if busy/error) |

### 2.6 Bluetooth LE (`include/js_ble.h`)

| Symbol | Signature & Description |
| --- | --- |
| `js_ble_connected` | `bool js_ble_connected(void)` — True when NimBLE GAP connection is active |
| `js_ble_gatt_ready` | `bool js_ble_gatt_ready(void)` — True when connected **and** GATT characteristic discovery has completed |
| `js_ble_write_raw` | `int js_ble_write_raw(const char *uuid_str, const uint8_t *data, size_t len, bool no_resp)` — Write raw bytes directly to a discovered GATT characteristic (`"ae01"` or 128-bit UUID) |

### 2.7 Wi-Fi, mDNS, Time & Settings (`include/js_wifi.h`, `include/js_mdns.h`, `include/js_time.h`, `include/js_settings.h`)

| Symbol | Signature & Description |
| --- | --- |
| `js_wifi_connect_now` | `bool js_wifi_connect_now(const char *ssid, const char *pass)` — Trigger STA Wi-Fi connection |
| `js_wifi_sta_info` | `void js_wifi_sta_info(const char **state, char *ip, size_t ipsz, int *rssi)` — Query STA state, IPv4, and RSSI |
| `js_wifi_get_ip` | `const char *js_wifi_get_ip(void)` — Current STA IPv4 string |
| `js_csi_start_raw`, `js_csi_stop_raw`, `js_csi_is_active_raw`, `js_csi_count_raw`, `js_csi_pop_amps_raw` | Wi-Fi CSI capture control + normalized 52-subcarrier LLTF ring pop (`include/js_csi.h`) |
| `js_mdns_update_ip` | `void js_mdns_update_ip(const char *ip)` — Update advertised mDNS IPv4 address |
| `js_time_set_tz_minutes` | `void js_time_set_tz_minutes(int min)` — Apply UTC offset in minutes |
| `js_time_sync_core` | `bool js_time_sync_core(const char *server, int timeout_ms, time_t *out_epoch)` — Blocking SNTP sync |
| `js_settings_get_int` | `int js_settings_get_int(const char *key, int def)` — Read integer setting from `/storage/settings.json` |
| `js_settings_get_bool` | `bool js_settings_get_bool(const char *key, bool def)` — Read boolean setting |
| `js_settings_get_num` | `double js_settings_get_num(const char *key, double def)` — Read numeric setting |
| `js_settings_get_str` | `const char *js_settings_get_str(const char *key, const char *def)` — Read string setting |
| `js_settings_json` | `const char *js_settings_json(void)` — Serialize settings JSON |
| `js_settings_apply_json` | `bool js_settings_apply_json(const char *json)` — Merge JSON object and persist |

### 2.8 System, Storage, Watchdog, Logs, Memory, OTA & REPL (`include/js_*.h`)

| Symbol | Signature & Description |
| --- | --- |
| `js_storage_is_ready` | `int js_storage_is_ready(void)` — Non-zero if `/storage` FatFS+WL is mounted |
| `js_run_app` | `int js_run_app(const char *path)` — Queue execution of a `.js` app |
| `js_watchdog_beat` | `void js_watchdog_beat(void)` — Kick the M5OS freeze watchdog |
| `js_logbuf_count` | `uint32_t js_logbuf_count(void)` — Number of buffered log lines in PSRAM |
| `js_logbuf_get` | `bool js_logbuf_get(uint32_t idx, char *buf, int sz)` — Copy a buffered log line |
| `js_mem_info` | `JSValue js_mem_info(JSContext *ctx)` — Return `{ heapFree, psramFree, ... }` JS object |
| `js_ota_begin`, `js_ota_write`, `js_ota_finish`, `js_ota_abort` | OTA partition streaming lifecycle |
| `js_ota_current_partition`, `js_ota_next_partition`, `js_ota_running_size`, `js_ota_read_at` | Active/target OTA partition inspection |
| `js_repl_eval_sync` | `bool js_repl_eval_sync(const char *code, int timeout_ms, char *out, size_t outsz)` — Evaluate JS on main loop |
| `js_timer_active_count`, `js_timer_clear` | Inspect active JS timer count and cancel timer by ID (`include/js_timer.h`) |
| `js_service_start_by_name`, `js_service_stop_by_name`, `js_service_set_enabled`, `js_service_is_enabled`, `js_service_count` | Manage background daemon services (`include/js_service.h`) |

### 2.9 Timing, RTOS & Hardware-FPU Math

| Symbol | Header / Description |
| --- | --- |
| `esp_timer_get_time` | `int64_t esp_timer_get_time(void)` — Microseconds since boot |
| `vTaskDelay` | `void vTaskDelay(TickType_t xTicksToDelay)` — FreeRTOS task yield/sleep |
| `sinf`, `cosf`, `tanf`, `atan2f`, `sqrtf`, `fabsf`, `roundf`, `floorf`, `ceilf`, `powf`, `logf`, `expf` | Single-precision `<math.h>` functions |
| ESP-IDF & Newlib `libc` | Automatically resolved when `CONFIG_ELF_LOADER_ESPIDF_SYMBOLS=y` and `CONFIG_ELF_LOADER_LIBC_SYMBOLS=y` (e.g. `memcpy`, `memset`, `snprintf`, `malloc`, `free`, `fopen`, `fread`, `mbedtls_*`, `spi_*`, `ble_*`) |

---

## 3. Existing Native Modules

| Module | Source | Purpose |
| --- | --- | --- |
| `lib/fire.elf` | `fire.c` | `320x240` (2x2 scaled `160x120` DRAM buffer) real-time fire effect |
| `lib/mandelbrot.elf` | `mandelbrot.c` | Interactive Mandelbrot fractal explorer using FPU `float` + fixed-point pan/zoom |
| `lib/life.elf` | `life.c` | Conway's Game of Life (`80x60` 4x4 scaled) |
| `lib/ulab_native.elf` | `ulab_native.c` | Vector math / dot-product / array processing primitives |
| `lib/hb_car.elf` | `hb_car.c` | HB-R4304 BLE RC Car smooth IMU (`atan2f` + 2-stage low-pass + cubic expo + slew limiter) + direct `js_ble_write_raw` packet engine |
| `lib/sand.elf` | `sand.c` | Internal-SRAM full-screen `320x240` (`64x48` @ `5x5` px, row-band `flushRect`) two-phase Sand + Water seepage/displacement + IMU 360° gravity + BMM150 iron-filing swirl + side NeoPixels |
| `lib/fluid.elf` | `fluid.c` | Real-time spatial-hash 2D SPH fluid (`80x60` @ `4x4` metaball surface + foam crests, `fast_inv_sqrt`) with 4 fluid modes, 360° IMU gravity, BMM150 vortex & NeoPixels |
| `lib/spectrum.elf` | `spectrum.c` | Real-time 128-pt Radix-2 FFT audio spectrum (`8000 Hz` ADC1 capture via `js_audio_mic_read_raw`), Bars / Scope+FFT / Waterfall rendering + NeoPixel VU |
| `lib/wifi_human.elf` | `wifi_human.c` | Wi-Fi CSI 52-subcarrier human/motion detector (`js_csi_pop_amps_raw`) with motion graph, waterfall heatmap & NeoPixel radar |
| `hello_native.elf` | `hello_native.c` | Minimal starter template |

---

## 4. Rule for Future Firmware Libraries

Any new C subsystem added to `m5stack-quickjs/main/` **must**:
1. Expose clean raw C helper functions in its `js_<mod>.h` header (without requiring `JSContext` allocations).
2. Add all raw C helpers via `ESP_ELFSYM_EXPORT(...)` to `s_native_syms[]` in `main/js_native.c`.
3. Copy the updated `js_*.h` header into `native_modules/include/` and update this document.
