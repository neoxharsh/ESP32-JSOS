# Project Transfer: M5Stack Fire Scriptable OS (M5OS)
**Last Updated:** Dec 12, 2026
**Status:** Stable / Feature-Complete (Core)

## 1. Project Overview
M5OS is a lightweight, scriptable operating system for the M5Stack Fire. It integrates a **QuickJS** engine with native C bindings for hardware control, allowing users to write applications in JavaScript that run directly on the ESP32.

### Key Capabilities:
- **JS-Driven UI**: Direct access to the ILI9342C display.
- **Persistent Storage**: Apps are stored on a FAT partition (`/storage`).
- **Self-Healing Boot**: Embedded fallback apps are flashed with the firmware and deployed automatically if the storage is empty or corrupted.
- **Wireless Transfer**: HTTP server for Wi-Fi app uploads.
- **Serial Transfer**: `PUT` protocol for fast serial app updates.

---

## 2. Hardware Map (M5Stack Fire)
- **CPU**: ESP32-D0WDQ6 (Dual Core, 240MHz)
- **Memory**: 4MB PSRAM (mapped for QuickJS Heap)
- **Display**: ILI9342C (SPI, 320x240)
    - MOSI: GPIO23, SCLK: GPIO18, CS: GPIO14, DC: GPIO27, RST: GPIO33, BL: GPIO32
- **Buttons**: A: GPIO39, B: GPIO38, C: GPIO37 (Active Low)

---

## 3. Software Architecture
### C Layer (ESP-IDF v5.3)
- `main.c`: System entry, QuickJS runtime initialization, and the main `app_loop`.
- `js_app_loader.c`: Handles loading `.js` files from FAT storage and the self-healing deployment of embedded apps.
- `js_display.c`: High-performance SPI driver for the ILI9342C.
- `js_transfer.c`: Implements the Wi-Fi HTTP server and Serial `PUT` protocol.
- `js_embedded.h`: Auto-generated header containing JS apps as C-strings.

### JavaScript Layer
- `main.js`: The default boot application (Bouncing Ball Demo).
- `menu.js`: App launcher menu.
- `ball.js`, `wave.js`, `triangle.js`: Demo applications.

---

## 4. The "Failed Iterations" & Fix Log ⚠️
*Crucial: Read this to avoid re-introducing old bugs.*

### A. The "Unexpected End of String" Bug (Critical)
**The Symptom**: Apps would upload via serial but fail to run with a `SyntaxError: unexpected end of string`.
**Why it didn't work**: 
1. UART noise and system logs were being interleaved into the file data during upload.
2. The `fopen(path, "r")` (text mode) was translating `\r\n` to `\n`, causing the actual byte count to differ from the expected file size.
**The Fix**: 
- Added `uart_flush_input()` before every file transfer to clear the buffer.
- Switched to `fopen(path, "rb")` (binary mode) for all reads/writes.
- Passed the actual `read_size` to `JS_Eval` instead of relying on `strlen`.

### B. The Watchdog Reset (`task_wdt`)
**The Symptom**: The device would crash/reboot every few seconds if no JS loop was registered.
**Why it didn't work**: The `vTaskDelay` was placed *inside* the JS function call block. If no JS function existed, the C loop became a "tight loop," starving the IDLE task.
**The Fix**: Moved `vTaskDelay(pdMS_TO_TICKS(16))` to the bottom of `app_loop` so it executes regardless of JS state.

### C. The "Invisible Border" & UI Glitches
**The Symptom**: Borders were either not appearing, shifted, or overlapping the animation.
**Why it didn't work**: Hardcoded coordinates (e.g., `320, 240`) were used, and the ball logic didn't account for the border thickness.
**The Fix**: Implemented a `drawBorder()` helper using `display.width/height` and updated animation physics to bounce off the inner border edges.

### D. Brittle Deployment
**The Symptom**: Any failed serial upload left a truncated file that blocked the device from booting.
**The Fix**: Implemented **Self-Healing Deployment**. The loader now checks the size of `main.js`. If it is `< 1000 bytes`, it is marked as corrupted and automatically overwritten by the embedded image.

### E. Embedded-App Truncation Bug (fixed Dec 12)
**The Symptom**: Same `SyntaxError: unexpected end of string` as (A), but on *self-deployed* embedded apps on a fresh/formatted device.
**Why it happened**: The generator script computed each app's `size` with `len(content)` (Python *characters*), but the C string literal is UTF-8 *bytes*. Apps with em-dashes (—, 3 bytes / 1 char) in comments got sizes 2 bytes short per em-dash. `js_app_loader.c` deploys via `fwrite(content, 1, size)`, silently truncating the tail — `main.js` lost its last 4 bytes (`console.log("Loop registered — running` → unterminated string), `menu.js` lost 8. The `< 1000 bytes` corruption check did NOT catch it (truncated main.js was 1552 bytes).
**The Fix**: `tools/gen_embedded.py` (moved out of /tmp, which is lost on reboot) now uses `len(content.encode('utf-8'))`. Regenerated `js_embedded.h`; all 5 apps verified byte-exact. **If you add multi-byte characters to any app, always regenerate with this script.**
**Verified on hardware (Dec 12)**: flashed fixed firmware + erased the storage partition (the old truncated 1552-byte `main.js` slipped past the `<1000` corruption check). Fresh boot: FAT formatted, all 5 apps deployed at full sizes (main.js=1556), `main.js` executed with no SyntaxError, animation loop running (~12 fps — full-screen SPI flushes are ~80 ms each; the demo's "Frames rendered: 300" log arrives ~24 s in, so don't panic if a short serial capture shows nothing). Note: opening /dev/ttyUSB0 can reset the board via the DTR/RTS auto-reset circuit — that's normal, not a crash.

---

## 5. Build & Flash Instructions

> **⚠️ Device recovery — always ask the user to reset the board.** The agent cannot
> power-cycle the device physically. If flashing fails with "Failed to communicate
> with the flash chip", esptool reads return 0x00 / `flash_id` shows `00:0000`, or the
> device boot-loops with "flash read err", the flash chip is likely STUCK after a
> brownout (happened Dec 12: power dropped mid-flash). ESP32 resets and USB reconnects
> do NOT fix a stuck flash chip — only full power removal does. Ask the user to:
> **power switch OFF → unplug USB → wait 15–20 s → plug back in → power ON.**
> Prevention: good short data cable, direct PC port (no hub), healthy battery.

1. **Environment**: ESP-IDF v5.3. NOTE: system `python3` is now 3.15 (brew), which IDF 5.3 rejects — activate the py3.13 venv FIRST, or `export.sh` fails with "Cannot import module esp_idf_monitor":
   ```bash
   cd ~/Projects/ESP32-JSOS/m5stack-quickjs
   . ~/.espressif/python_env/idf5.3_py3.13_env/bin/activate
   . ~/esp-idf/export.sh
   idf.py -p /dev/ttyUSB0 build flash
   ```
   (Do not pipe `export.sh` into `tail`/`head` — the pipeline runs it in a subshell and the environment is lost.)
2. **Adding New Apps**:
   - Place `.js` files in the `apps/` folder.
   - Run `python3 tools/gen_embedded.py` to update `main/js_embedded.h` (sizes are UTF-8 byte counts — see §4.E).
   - Re-flash the firmware.

---

## 6. Current JavaScript API
### `display`
- `clear(color)`
- `fillRect(x, y, w, h, color)`
- `fillCircle(x, y, r, color)`
- `drawLine(x1, y1, x2, y2, color)`
- `setText(text, x, y, color)`
- `flush()` (Required to push buffer to hardware)

### `buttons`
- `isPressed(key)` (0=A, 1=B, 2=C)
- `wasPressed(key)`

### `m5stack`
- `setLoop(func)`: Registers the main animation/logic loop.
- `millis()`: Returns system uptime in ms.
- `gc()`: Triggers QuickJS Garbage Collection.

---

## 7. Pending TODOs
- [ ] **Font Scaling**: Implement a size parameter in `setText`.
- [ ] **Async Timers**: Implement `setTimeout`/`setInterval` by calling `JS_ExecutePendingJob` in the C loop.
- [ ] **Full 8MB PSRAM**: Enable `CONFIG_SPIRAM_BANKSWITCH_ENABLE` to access the full 8MB on the Fire.
