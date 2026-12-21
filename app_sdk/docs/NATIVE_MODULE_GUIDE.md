# Native C Module Development Guide (`ESP32-JSOS`)

Native modules compile C code into position-independent shared ELF objects (`.elf`) loaded at runtime by `loadNative("lib/mymod.elf")` via `espressif/elf_loader` (`dlopen` / `dlsym`). This gives **full native Xtensa speed** (~50–200× faster than JS loops) with **direct access to the framebuffer, SPI DMA, I2C, IMU, Mag, Mic, BLE, NeoPixels, and hardware FPU math**, without recompiling or flashing the base firmware.

---

## 1. Prerequisites & Build Workflow

Only the **Xtensa ESP32 GCC toolchain** (`xtensa-esp32-elf-gcc`, `xtensa-esp32-elf-nm`, `xtensa-esp32-elf-size`) is needed—no ESP32-JSOS firmware repository is required.

```bash
# Build & audit symbols cleanly:
./scripts/build_native.sh my_module.c

# Upload to /storage/lib/ and reboot (recommended when replacing an already-loaded .elf):
./scripts/deploy.sh my_module.elf lib --reboot
```

Under the hood, `scripts/build_native.sh` runs:
```bash
xtensa-esp32-elf-gcc \
    -mlongcalls -fno-common -fPIC -O2 -shared \
    -I"<sdk>/include" \
    -include "<sdk>/include/compat.h" \
    -nostdlib -e js_init_module \
    my_module.c -o my_module.elf
```
Then it audits `xtensa-esp32-elf-nm -u my_module.elf` against `symbols/exported_symbols.txt`.

> **Why no `.dll` / `.so` / `.a` import file?**
> `-nostdlib -shared` produces a dynamic ELF whose undefined symbols (`U`) remain symbolic in `.dynsym`. When `loadNative()` loads the `.elf` on the ESP32, the firmware's custom symbol resolver maps every `U` symbol straight to its live address in flash/IRAM.

---

## 2. Entry Point & QuickJS C Bindings

Every module must define `JSValue js_init_module(JSContext *ctx)`:

```c
#include "quickjs.h"

static JSValue native_add(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    int32_t a = 0, b = 0;
    if (argc < 2 || JS_ToInt32(ctx, &a, argv[0]) || JS_ToInt32(ctx, &b, argv[1]))
        return JS_ThrowTypeError(ctx, "add(a, b) expects two ints");
    return JS_NewInt32(ctx, a + b);
}

JSValue js_init_module(JSContext *ctx)
{
    JSValue mod = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, mod, "add", JS_NewCFunction(ctx, native_add, "add", 2));
    return mod;
}
```

> **Important:** Use `JS_SetPropertyStr(ctx, mod, "fn", JS_NewCFunction(...))` cleanly rather than `JS_SetPropertyFunctionList` (not exported). See `symbols/exported_symbols.txt` for all 187 exported QuickJS, C hardware, libc, lwIP, and math symbols.

---

## 3. Hardware & OS C Headers (`app_sdk/include/`)

Include only the headers you need (e.g. `#include "js_display.h"`):

| Header | Key Raw C Functions Exported |
| --- | --- |
| `js_display.h` | `uint16_t *js_display_framebuffer(void)` (PSRAM RGB565), `int js_display_width(void)`, `int js_display_height(void)`, `void js_display_hw_flush(void)`, `void js_display_hw_flush_rect(int x, int y, int w, int h)`, `js_display_draw_image(...)` |
| `js_input.h` | `bool js_button_state(int idx)`, `bool js_button_was_pressed(int idx)`, `bool js_button_was_released(int idx)` (`0=A, 1=B, 2=C`) |
| `js_imu.h` | `bool js_imu_setup_raw(int addr)` (`0` = auto), `bool js_imu_read_raw(float *ax, float *ay, float *az, float *gx, float *gy, float *gz, float *temp)` |
| `js_mag.h` | `bool js_mag_read_raw(int16_t *x, int16_t *y, int16_t *z)` (ensure `mag.setup()` ran in JS or via I2C first) |
| `js_i2c.h` | `esp_err_t js_i2c_read_regs(uint16_t addr, uint8_t reg, uint8_t *buf, size_t len)`, `js_i2c_write_reg`, `js_i2c_write_burst` |
| `js_audio.h` | `int js_audio_mic_read_raw(void)` (12-bit ADC1 GPIO34), `void js_audio_stop_raw(void)`, `bool js_audio_web_tone(int freq, int ms)` |
| `js_neopixel.h` | `void js_np_set_pixel_raw(int idx, uint8_t r, uint8_t g, uint8_t b)`, `void js_np_fill_raw(uint8_t r, uint8_t g, uint8_t b)`, `bool js_np_show_raw(void)` |
| `js_ble.h` | `bool js_ble_connected(void)`, `bool js_ble_gatt_ready(void)`, `int js_ble_write_raw(const char *uuid, const uint8_t *data, size_t len, bool no_resp)` |
| `js_power.h` | `int js_power_battery_level(void)`, `bool js_power_charging(void)` |
| `js_wifi.h` | `bool js_wifi_connect_now(ssid, pass)`, `void js_wifi_sta_info(...)`, `const char *js_wifi_get_ip(void)` |
| `js_csi.h` | `js_csi_start_raw(probe_hz)`, `js_csi_stop_raw()`, `js_csi_is_active_raw()`, `js_csi_count_raw()`, `js_csi_pop_amps_raw(...)` |
| `js_crypto.h` / `js_settings.h` / `js_timer.h` / `js_service.h` / `js_watchdog.h` | `js_watchdog_beat()`, `js_settings_get_*()`, `js_timer_*()`, `js_service_*()`, `js_mem_info()` |
| `esp_timer.h` | `int64_t esp_timer_get_time(void)` (microseconds since boot) |
| Math (`<math.h>`) | Single-precision only: `sinf`, `cosf`, `tanf`, `atan2f`, `sqrtf`, `fabsf`, `roundf`, `floorf`, `ceilf`, `powf`, `logf`, `expf` |
| Libc & sockets | `memcpy`, `memset`, `strlen`, `strcmp`, `malloc`/`calloc`/`realloc`/`free`, `printf`, `lwip_*` (see `symbols/exported_symbols.txt`) |

---

## 4. Critical Xtensa ESP32 Constraints & Performance Rules

1. **Avoid runtime `float` division (`/`)**: ESP32 Xtensa LX6 has no single-precision division instruction and `__divsf3` is NOT in `exported_symbols.txt`. Precompute reciprocals or multiply (`x * (1.0f / 128.0f)`, `x * 0.5f`), or use integer/fixed-point arithmetic or `fast_inv_sqrt`.
2. **Use `float` (`1.0f`), NOT `double` (`1.0`)**: Most `double` libgcc helpers (`__extendsfdf2`, `__floatsidf`, `__truncdfsf2`, `__floatdisf`) are not exported. Always suffix float constants with `f` and cast `int64_t` deltas to `(int32_t)` before converting to `float`.
3. **Internal SRAM `.bss` vs PSRAM (`js_malloc`)**:
   - Static arrays (`static uint16_t buf[...]`) live in fast **internal DRAM** (`~61 KB` total free at boot). Keep hot per-pixel / physics buffers compact (`<= 38 KB` `.bss`) so they run ~10× faster than PSRAM!
   - Large cold assets should be allocated with `js_malloc` (allocates in 4 MB PSRAM).
4. **Module Caching Across App Launches**:
   - Once `loadNative("lib/mod.elf")` loads an `.elf` in RAM, `elf_loader` caches it until the device reboots. Whenever you upload an updated `.elf`, pass `--reboot` to `./scripts/deploy.sh` (or call `POST /api/reboot`) before testing.
5. **DMA & RGB565 Byte Order**:
   - Write normal little-endian RGB565 (`((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)`) into `js_display_framebuffer()`. Both `js_display_hw_flush()` / `js_display_hw_flush_rect()` (and JS `display.flush()` / `display.flushRect()`) swap bytes over SPI DMA automatically!
   - For partial updates, `js_display_hw_flush_rect(x, y, w, h)` sends only the dirty vertical rows/region using ping-pong DMA.
