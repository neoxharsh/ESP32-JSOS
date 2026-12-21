# Project Transfer: M5Stack Fire Scriptable OS (M5OS)
**Last Updated:** Dec 12, 2026
**Status:** Stable / Feature-Complete (Core)

## 1. Project Overview
M5OS is a lightweight, scriptable operating system for the M5Stack Fire. It integrates a **QuickJS** engine with native C bindings for hardware control, allowing users to write applications in JavaScript that run directly on the ESP32.

### Key Capabilities:
- **JS-Driven UI**: Direct access to the ILI9342C display (+ 23 bundled apps:
  sensors, Wi-Fi/BLE tools, simulations, display benchmark, widget framework).
- **Persistent Storage**: Apps are stored on a FAT partition (`/storage`,
  long-file-name enabled).
- **Self-Healing Boot**: Embedded fallback apps are flashed with the firmware
  and deployed automatically if missing or corrupted.
- **Web File Manager**: HTTP server on the transfer AP — browse, upload
  files/folders, delete, configure Wi-Fi, reboot (http://192.168.4.1/).
- **Boot Wi-Fi Auto-Connect**: `/storage/wifi.json` → connect + timezone at
  every boot (enables NTP clock/calendar without manual setup).
- **Network Client**: `net.get()` (HTTP) + `net.tcping()` from JS.
- **Serial Transfer**: `PUT` protocol for fast serial app updates.

---

## 2. Hardware Map (M5Stack Fire)
- **CPU**: ESP32-D0WDQ6 (Dual Core; firmware runs at 160MHz — proven config)
- **Memory**: 4MB PSRAM (the Fire's official spec — earlier "8MB" notes were
  wrong; the IDF driver and the owner's tests both confirm 4MB). All 4MB are
  in the heap; QuickJS allocates from there. Flash: 16MB.
- **Display**: ILI9342C (SPI, 320x240)
    - MOSI: GPIO23, SCLK: GPIO18, CS: GPIO14, DC: GPIO27, RST: GPIO33, BL: GPIO32
- **Buttons**: A: GPIO39, B: GPIO38, C: GPIO37 (Active Low)
- **I2C bus** (internal + GROVE A): SDA: GPIO21, SCL: GPIO22. Onboard devices
  (verified by boot-time scan):
    - **SH200Q** 6-axis IMU @ 0x6C (this unit; later Fire revisions use the
      MPU6886 @ 0x68 — the `imu` module auto-detects both)
    - **BMM150** 3-axis magnetometer @ 0x10 (suspended until powered via
      reg 0x4B — `mag.setup()` handles this)
    - **IP5306** power management @ 0x75
- **Speaker**: ESP32 internal DAC on **GPIO25** (1W speaker; no I2S codec)
- **Microphone**: analog mic on **GPIO34** (ADC1_CH6)
- **LED bar**: **10× SK6812 RGB** on **GPIO15** (M5GO base "LED strip SIG";
  official Fire spec — early notes saying "3 LEDs" were wrong). M5Stack docs
  recommend open-drain for bit-banging; the RMT driver (push-pull) works.
- **Battery**: managed by the **IP5306** @ 0x75 — there is NO battery-voltage
  ADC on the Fire. The IP5306 reports a coarse 5-step level (reg 0x78 [7:4]:
  0x0=100%, 0x8=75%, 0xC=50%, 0xE=25%, other=0%), charging (reg 0x70 bit3)
  and full (reg 0x71 bit3). The `power` module wraps these.
- **TF card slot**: shares LCD SPI (CS: GPIO4)
- ⚠️ **GPIO16/17 are tied to PSRAM on the Fire — never use them.**
- ⚠️ **The Fire cannot be powered off while USB is connected** (official
  docs): the red button single-click = reset, double-click = power-off only
  when unplugged. This matters for flash-chip-hang recovery (§5).

---

## 3. Software Architecture
### C Layer (ESP-IDF v5.3)
- `main.c`: System entry, QuickJS runtime initialization, and the main `app_loop`.
- `js_app_loader.c`: Handles loading `.js` files from FAT storage and the self-healing deployment of embedded apps.
- `js_display.c`: High-performance SPI driver for the ILI9342C.
- `js_transfer.c`: Implements the Wi-Fi HTTP server and Serial `PUT` protocol.
- `js_mem.c`: PSRAM memory manager — QuickJS PSRAM-first allocator,
  boot-time memory map, `m5stack.memInfo()` backing.
- `js_i2c.c`: Generic I2C master (classic `driver/i2c.h` — the new
  `esp_driver_i2c` master acknowledged nothing on Fire hardware; the classic
  driver is what M5Stack's own frameworks use). Boot-time bus scan is logged.
- `js_spi.c`: Generic SPI master (one active device; default host SPI3 —
  the display owns SPI2).
- `js_neopixel.c`: WS2812/SK6812 strips via the RMT bytes encoder
  (Fire LED bar = GPIO15).
- `js_imu.c`: SH200Q (@0x6C) / MPU6886 / MPU6050 (@0x68/0x69) auto-detect.
- `js_mag.c`: BMM150 magnetometer (@0x10), raw counts out.
- `js_audio.c`: speaker via DAC continuous DMA (GPIO25) + tone generator;
  mic via ADC1 oneshot (GPIO34).
- `js_wifi.c`: Wi-Fi station scan/connect coexisting with the transfer AP
  (APSTA mode).
- `js_ble.c`: Bluetooth LE via NimBLE — lazily initialized (~45KB internal
  RAM only when a JS app uses it); scan/connect.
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

### F. The `setLoop`-from-inside-the-loop Crash (fixed Dec 12)
**The Symptom**: A JS app that called `m5stack.setLoop(...)` from *inside* its own loop (e.g. to hand over to another loop) crash-looped the device: `Guru Meditation Error (LoadProhibited)` → `invalid opcode` → reboot, forever.
**Why it happened**: `js_m5stack_set_loop()` did `JS_FreeValue(g_loop_func)` before installing the new function. If the function being replaced was the one *currently executing*, that free dropped the last reference (the QuickJS call frame does not own one), freeing the running function's bytecode mid-execution. The VM then hit an invalid opcode, and building the error backtrace walked the corrupted frame chain into a second crash.
**The Fix**: the old loop function is now stashed in `g_loop_pending_free` and only released in `app_loop()` after the current `JS_Call` has returned.
**Verified on hardware (Dec 12)**: the hardware self-test app re-registers an empty loop from inside itself at the end — clean run, no reboots.

### G. Magnetometer "not updating" — BMM150 init hardened (fixed Dec 12)
**The Symptom**: the compass app showed frozen values.
**Root cause / hardening**: the original `mag.setup()` matched Bosch's wake sequence but left the op-mode register to chance (read-modify-write of a possibly-garbage read) and never configured the preset repetitions. Rewritten to the exact Bosch SensorAPI v2.0.0 flow: write 0x4B=0x01 directly (a glitched RMW could have written 0x82 = accidental soft-reset), wait 5 ms, verify chip ID 0x32, write 0x4C=0x00 explicitly (normal mode, 10 Hz ODR, no self-test), set the "regular" preset (REP_XY 0x51=4, REP_Z 0x52=7). New `mag.status()` exposes the data-ready register (0x48 bit0) + live register values so an app can prove the sensor is converting; `mag.read()` falls back to per-axis reads if the burst read fails. NOTE: M5Stack docs warn the BMM150 is disturbed by stray magnets (the Fire's own speaker magnet is nearby) — apps offer a button tare.

### H. NeoPixel: wrong LED count + fragile `show()` (fixed Dec 12)
**The Symptom**: "LEDs do not work" and the app "gets stuck".
**Fixes**: (1) the Fire's bar is **10× SK6812 on GPIO15** (official spec), not 3 — apps now drive all 10; (2) `neopixel.show()` no longer throws when the RMT TX queue is still busy with the previous frame (that throw killed the app through the menu shell's error handler) — it returns `false` and the app drops the frame; (3) the pixel buffer moved from PSRAM to internal RAM (30 bytes) to avoid any RMT-over-PSRAM/cache interaction with Wi-Fi; (4) `setup()` waits for in-flight TX before tearing down a previous channel.

### I. Flash-chip hang after heavy write sessions (Dec 12)
After a burst of LittleFS writes (12-app redeploy), the flash chip stopped answering: boot loop `rst:0x10 (RTCWDT_RTC_RESET)` + `flash read err, 1000`, and `esptool flash_id` returns `Manufacturer: 00 Device: 0000`. **USB/serial reset cannot fix it** — and the Fire cannot be powered off while USB is connected (official docs), so the *only* recovery is: **unplug the USB cable**, wait ~20 s, replug. Firmware in flash survives (communication hang, not corruption). See §5.
**Recovery that works (proven Dec 12):** chunked esptool writes (partition table + bootloader, then the app in 256 KB chunks, one esptool session per chunk). esptool's own resets are safe; **naive Python RTS/DTR "resets" hang the chip** — avoid them (use `/api/reboot` or the power button instead).

### J. FAT 8.3 filename limit broke app deployment (fixed Dec 12)
**The Symptom**: `Failed to open /storage/apps/displaybench.js for deployment (errno=22: Invalid argument)` while every other app deployed fine.
**Root cause**: the storage is **FAT (esp_vfs_fat + wear-levelling)** with `CONFIG_FATFS_LFN_NONE=y` — 8.3 filenames only. All earlier app names happened to be ≤8 chars before `.js`; `displaybench.js` (12) doesn't fit.
**The Fix**: `CONFIG_FATFS_LFN_HEAP=y` (sdkconfig + defaults). Existing 8.3 entries stay accessible; new files get long names. Also bumped `CONFIG_LWIP_MAX_SOCKETS` 4→8 (the http server uses 3 sockets internally; 4 total left no room for the file manager's `max_open_sockets=3` — httpd failed to start) and the VFS mount `max_files` 4→8.

### K. No battery-backed RTC → time via wifi.json + SNTP (Dec 12)
The Fire's clock is 0 after every power cycle. `/storage/wifi.json` (`{"ssid":..., "pass":..., "tz":...}`, writable via the web file manager or `wifi.saveConfig()`) makes the device **auto-connect Wi-Fi at boot** and apply the timezone; `time.sync()` (raw-socket SNTP) then sets the clock. Apps: `netclock`, `calendar`.

### L. NTP "random number" bug — fraction bits in the timestamp (fixed Dec 12)
**The Symptom**: every `time.sync()` set the clock to a different garbage value.
**Root cause**: the NTP transmit timestamp (response bytes 40..47) is a 64-bit
value = **32-bit whole seconds since 1900 + 32-bit fraction**. The parser built
the full 64-bit integer and subtracted the 1900→1970 bias from *that*, so the
per-response fraction (≈2.6×10⁹) ended up as ≈1.7×10¹⁹ seconds → cast to
`time_t` → different random garbage every sync. (Verified empirically: the
correct seconds field is just bytes 40..43, e.g. `EE C7 82 E6` → 4005555430 →
epoch 1796566630.) **Fix**: parse bytes 40..43 only, sanity-range 2010..2100,
log the raw bytes on failure.

### M. Timezone rework: minutes, manual offset (Dec 12)
`time.tz()` now takes/returns **minutes east of UTC** (old version took whole
hours AND had the POSIX TZ sign inverted — `TZ="UTC+9"` actually means UTC−9
in POSIX). The user's zone (Asia/Kolkata = UTC+5:30) needs half hours, so the
system moved to minutes (`time.tz(330)`) and applies the offset **manually**
(`gmtime_r(epoch + tz*60)` / reverse on `time.set`) — no dependency on
newlib's TZ-string parsing at all. `wifi.json` `tz` field = minutes; the web
UI TZ field = minutes (placeholder 330). netclock B/C adjust ±30 min.
`time.set(y,mo,d,h,mi,s)` interprets input as local time (uses a portable
days-from-civil conversion; this newlib lacks `timegm`).

### N. The LED bar mystery — missing `rmt_enable()` (fixed Dec 12)
**The Symptom**: the 10× SK6812 bar never lit (across two driver versions,
push-pull AND open-drain), AND the neopixel app hung so hold-B couldn't
return to the menu. The user proved the hardware fine by testing with the
factory (UiFlow) firmware — LEDs worked there.
**Root cause** (found by reading IDF 5.3 `rmt_tx.c` + M5Unified's
`LED_Strip_Class.inl`): `rmt_transmit()` only starts a transaction when the
channel FSM is in ENABLE state; it does **not** require/verify that — on a
never-enabled channel it queues the transaction, the CAS to start it fails,
and it returns **ESP_OK**. Nothing is ever sent, silently. After `trans_queue_depth`
frames the queue fills and the next `rmt_transmit()` blocks **forever**
waiting for completions that never come → the app loop (and thus the menu
shell's hold-B handler) froze.
**The Fix**: `js_neopixel.c` now ports M5Unified's proven recipe:
`rmt_enable()` after channel creation, 300/900/900/300 ns timing, an explicit
280 µs LOW reset code (bytes+copy encoder), pad normalized to push-pull
before channel creation, queue depth 4, and `queue_nonblocking=1` in show()
so the JS loop can never block.
**Lesson**: "sent successfully" from a driver ≠ data on the wire; when
hardware tests prove the bus fine, diff your driver against the vendor's
working one line by line.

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
- `setLoop(func)`: Registers the main animation/logic loop. Safe to call
  from inside the loop itself (the old function is released after the frame).
- `millis()`: Returns system uptime in ms.
- `gc()`: Triggers QuickJS Garbage Collection.
- `memInfo()`: Returns `{psramTotal, psramHeapTotal, psramHeapFree, psramHeapMinFree, internalTotal, internalFree}` (bytes) — see §8.
- `runApp(name)`: Runs `/storage/apps/<name>.js` (used by the menu).

### `i2c` — generic I2C master (bus: SDA21/SCL22 @100kHz by default)
- `setup(sda, scl, freqHz?)` — reconfigure the bus
- `scan()` — `[addr, ...]` of acknowledged 7-bit addresses
- `read8(addr, reg)` / `write8(addr, reg, val)`
- `read16(addr, reg)` / `write16(addr, reg, val)` (big-endian)
- `readBytes(addr, reg, len)` — `[b0, b1, ...]`
- `writeBytes(addr, reg, [b0, ...])`

### `spi` — generic SPI master (one active device; display owns SPI2)
- `setup({mosi, miso, sclk, cs, hz?, mode?, host?})` — host: 3 (VSPI,
  default) or 2 (HSPI — display, avoid). ⚠️ never use GPIO16/17.
- `transfer(txArray, rxLen?)` — full duplex; returns received bytes
- `write(txArray)` — write-only transaction
- `close()`

### `neopixel` — WS2812/SK6812 strips (Fire LED bar = **10× SK6812** on GPIO15)
- `setup(gpio, num, brightness?)`, `setPixel(i, r, g, b)`, `fill(r, g, b)`,
  `clear()`, `show()` (push buffer; returns **false** if the previous frame
  is still transmitting — drop the frame, don't treat it as an error),
  `count()`, `brightness(0..255)`

### `imu` — 6-axis motion (SH200Q @0x6C on this unit; MPU6886/MPU6050 @0x68/0x69 auto-detected)
- `setup(addr?)` — auto-detect when no address given
- `read()` — `{ax, ay, az (g), gx, gy, gz (deg/s), temp (°C)}`; ranges ±8g / ±2000°/s.
  Note: this SH200Q clone shows stable offsets (~1.3g on one axis, ~25°/s gyro
  at rest) — subtract resting values if you need precision; deltas/motion work fine.
- `whoami()` — raw chip-ID register

### `mag` — 3-axis magnetometer (BMM150 @0x10)
- `setup(addr?)` — Bosch-exact wake sequence (power bit → ID check → normal
  mode 10 Hz → regular preset repetitions)
- `read()` — `{x, y, z}` raw counts; heading = `Math.atan2(y, x)`
- `whoami()` — chip ID (0x32)
- `status()` — `{addr, chipId, powerBit, opMode, drdy, repXY, repZ}`;
  `drdy=1` proves the sensor is converting (reg 0x48 bit0)
- NOTE: stray magnetic fields skew readings (the Fire's speaker magnet is
  close by) — tare with resting offsets for precision.

### `power` — battery via IP5306 @0x75 (no voltage ADC on the Fire)
- `status()` — `{ok, level, charging, full, raw0, raw1, raw2, rawLevel}`;
  `level` is 0..100 in coarse 5 steps (or -1 if the IP5306 didn't answer)
- `level()`, `isCharging()`, `isFull()`

### `time` — RTC + SNTP (no battery-backed RTC on the Fire; clock = 0 on boot)
- `now()` — `{epoch, y, mo, d, h, mi, s, wd}` (wd: 0=Sunday); local time =
  UTC epoch + tz offset
- `epoch()` — Unix seconds
- `set(y, mo, d, h, mi, s)` — manual set (**interpreted as local time**)
- `tz()` / `tz(minutes)` — get / set timezone in **minutes east of UTC**
  (e.g. `time.tz(330)` = Asia/Kolkata UTC+5:30; range −720..+840)
- `sync(server?, timeoutMs?)` — blocking SNTP query (default pool.ntp.org,
  3 s); needs Wi-Fi STA connected; returns `{ok, epoch}` or `{ok:false, error}`

### `audio` — speaker (DAC GPIO25) + microphone (ADC GPIO34)
- `setup(rateHz?)` — default 22050
- `tone(freqHz, ms?)` — non-blocking tone (ms=0 → until `stop()`)
- `stop()`, `playing()`, `volume(0..255)`
- `micRead()` — one ADC sample 0..4095; `micLevel()` — 16-sample average

### `wifi` — station mode, coexists with the transfer AP
- `startScan()` / `scanBusy()` / `scanResults()` — `[{ssid, rssi, auth}, ...]` or null
- `connect(ssid, pass?)` / `disconnect()`
- `status()` — `{state: idle|connecting|connected|failed, ssid, ip, rssi}`
- `ip()` — string or ""
- `saveConfig(ssid, pass?, tz?)` — writes `/storage/wifi.json`; the device
  **auto-connects at boot** when that file exists (and applies `tz`)
- `loadConfig()` — `{ssid, tz, hasPass}` or null

### `net` — HTTP client (esp_http_client; **HTTP + HTTPS**; needs STA connected)
- `get(url, timeoutMs?)` — GET → `{ok, status, body, bytes, ms}` or
  `{ok:false, error}`; body capped at 16 KB; timeout default 5 s (max 20 s —
  freeze watchdog is 45 s)
- `post(url, body, contentType?, timeoutMs?)` — POST (default content type
  `application/octet-stream`) → same result shape
- `getJSON(url, timeoutMs?)` — GET + `JSON.parse(body)` →
  `{ok, data, status, ms, error?}` (`data` = parsed object or null)
- `tcping(host, port?, timeoutMs?)` — TCP connect time → `{ok, ms}` or
  `{ok:false, error}` (latency proxy; ICMP needs raw sockets)
- ⚠ No CA verification (no certificate bundle in this build) — fine for
  public JSON APIs; never send secrets over it.
- v17 note: HTTPS works (weather.js uses Open-Meteo). TLS needs ~50 KB
  transient internal RAM — on OOM the call returns `{ok:false}` gracefully.

### Web configurator (http://192.168.0.x/ or **http://m5fire.local/** — AP `M5Stack-QuickJS`/`quickjs123` @ 192.168.4.1)
Five tabs: **Files** (browse/upload/download/rename/mkdir/delete),
**Config** (Wi-Fi boot-connect + settings.json editor), **Device** (status,
CPU/heap health, LED bar control, tone test, reboot), **Logs** (live serial
tail), **OTA** (firmware upload + backup download). JSON API behind it:
`GET /api/list?path=<rel>`, `POST /api/upload?path=<dir>&name=<rel>`,
`POST /api/delete?path=<rel>`, `GET /api/download?path=<rel>`,
`POST /api/rename?path=<rel>&name=<new>`, `POST /api/mkdir?path=<rel>`,
`GET|POST /api/wifi`, `POST /api/wifi/forget`, `GET /api/status`,
`GET|POST /api/settings`, `GET /api/logs?since=<n>`, `GET /api/sys`,
`POST /api/cmd` (`{type:"led",r,g,b}` / `{type:"ledoff"}` /
`{type:"tone",freq,ms}` — freq 0 stops), `GET /api/ota/status`,
`POST /api/ota` (body = .bin image), `GET /api/firmware/backup`,
`POST /api/reboot`. Paths relative to `/storage`; traversal rejected.
Legacy `POST /upload?name=<file>` and the serial `PUT` protocol still work.

### `ble` — Bluetooth LE (NimBLE; stack starts lazily on first use)
- `init()` / `ready()`
- `startScan(ms?)` (default 5000; 0 = until `stopScan()`), `stopScan()`, `scanBusy()`
- `scanResults()` — `[{address, rssi, name}, ...]` or null
- `connect("AA:BB:CC:DD:EE:FF")` / `disconnect()`
- `status()` — `{state: off|ready|scanning|connected, address}`

### v17 feature batch (Dec 12) — new modules
- `settings` — persistent `/storage/settings.json`:
  `get(key)`, `set(key, val)` (debounced save), `all()`, `save()`.
  Keys: `bootApp` (kiosk auto-launch, ""=menu), `autoNtp` (bool),
  `ntpServer`, `volume`, `ledBrightness`, `weatherName/Lat/Lon`.
  Web-editable in the Config tab.
- `fs` — file helpers (relative paths → `/storage`, absolute pass through):
  `readText(p)` (256 KB cap), `writeText(p, s)`, `appendText(p, s)`,
  `exists(p)`, `remove(p)`, `size(p)`, `list(dir?)`, `mkdir(p)`.
- `sd` — microSD (CS=4, SCK/MOSI shared with LCD → **bus handover**):
  `mount()` (LCD display PAUSES while mounted — panel holds last frame),
  `unmount()` (display resumes), `mounted()`, `info()` →
  `{totalMB, freeMB}`, `list(dir?)`, `readText(p)`, `writeText(p, s)`,
  `exists(p)`, `remove(p)`, `mkdir(p)`. File ops require a prior mount().
- `mqtt` — MQTT client (IDF esp-mqtt): `setup(broker, port?, clientId?,
  user?, pass?)`, `status()` → `{connected, broker, port, dropped}`,
  `subscribe(topic, qos?)`, `unsubscribe(topic)`, `publish(topic, payload,
  retain?)` → queued bytes, `poll()` → `{topic, payload}|null` (**call
  every loop** — events are queued by the MQTT task, drained here),
  `stop()`. Messages > buffer arrive as several poll() entries.
- `temp` — ⚠ **stub**: the classic ESP32-D0WDQ6 has no reachable
  temperature sensor in IDF 5.3 (both drivers gated behind
  `CONFIG_SOC_TEMP_SENSOR_SUPPORTED`, which this chip lacks). `read()`
  throws; `/api/sys` reports `"temp": null`. Hall sensor: same situation
  (registers exist, no readout path) — the BMM150 mag covers magnets.
- `watchdog` — freeze protection: `beat()` (manual kick for >45 s
  blocking ops), `status()` → `{beats, silentMs, timeoutMs}`. The C loop
  beats automatically; 45 s of silence → logged reboot.
- `audio` additions — `recordStart(file?, rateHz?, maxSec?, shift?)`
  (default record.wav @ 11025 Hz, 30 s, shift 4; 8-bit PCM mono),
  `recordStop()`, `recording()`, `recordLevel()` (0..100, -1 idle),
  `recordInfo()` → `{recording, file, samples, seconds, rate}`,
  `playWav(file)` (8/16-bit PCM mono). `stop()`/`playing()` cover both
  tone and WAV. `micRead`/`micLevel` return -1 while recording.
- `time` addition — auto-NTP after every Wi-Fi connect (settings-gated,
  6 h re-sync); `js_time_sync_core()` is the C-callable NTP exchange.

### Network services (beyond HTTP)
- **mDNS**: `m5fire.local` → current STA IP (custom responder; this IDF
  has no mdns component). Updates on connect/disconnect.
- **TCP REPL**: `nc <fire-ip> 3333` — line-based JavaScript console.
  Evaluated on the main task (QuickJS is single-threaded); console.log
  output is captured into the response. `exit`/`quit` closes.
- **OTA**: `POST /api/ota` streams a .bin into the inactive slot
  (ota_0/ota_1, 2.5 MB each), verifies the image checksum, marks it
  bootable, reboots. `GET /api/firmware/backup` downloads the running
  image. `factory` + `storage` keep their original addresses — installs
  upgrade in place.

---

## 7. Pending TODOs
- [x] **Font Scaling**: `display.setTextSize(1..8)` — done Dec 12.
- [ ] **Async Timers**: Implement `setTimeout`/`setInterval` by calling `JS_ExecutePendingJob` in the C loop.
- [ ] **BLE GATT**: `ble` module currently does scan/connect; add service
      discovery + read/write/notify once a use case needs it.
- [ ] **Audio playback**: `audio` does tones now; add WAV streaming from
      /storage (DAC continuous mode) if needed.
- [x] **PSRAM for QuickJS** — done Dec 12: QuickJS now allocates from the Fire's
      PSRAM (was: internal SRAM only). The original "full 8MB" goal turned out to
      be moot — the Fire is officially 4MB — and bank switching is disabled due
      to an ESP-IDF v5.3 bug. Full story in §8.

---

## 8. Memory Architecture — PSRAM for QuickJS (Dec 12)

### Hardware reality check: the Fire has 4MB, not 8MB, of PSRAM
Earlier notes in this project claimed the Fire carries 8MB quad PSRAM. That
was wrong — M5Stack's official spec (m5-docs `core/fire.md`) lists **4MB
PSRAM + 16MB flash**, and both the IDF driver and the owner's own tests
confirm 4MB on this unit:

```
I (617) esp_psram: Found 4MB PSRAM device
```

So there is no >4MB region to unlock on this hardware; the "full 8MB" goal is
moot. The ESP32 MMU maps at most 4MB of PSRAM anyway, and the whole detected
4MB is now in the heap.

### The real problem that was fixed: QuickJS never used PSRAM
The build uses `CONFIG_SPIRAM_USE_CAPS_ALLOC` (plain `malloc()` stays in
internal RAM), but QuickJS was created with `JS_NewRuntime()` and plain
`malloc()` — so the entire JS heap lived in the ~250KB of internal SRAM,
and the "4MB PSRAM limit" / "PSRAM available" log lines were decorative.

**Fix (this is what shipped):**
1. **`main/js_mem.c`** (new) — QuickJS now runs via `JS_NewRuntime2()` with a
   **PSRAM-first allocator**: `heap_caps_malloc(..., MALLOC_CAP_SPIRAM)` with
   `malloc()` fallback; frees route through `heap_caps_free()`; realloc never
   uses plain `realloc()` on external pointers. Also provides
   `js_mem_init()` (boot memory-map log) and `m5stack.memInfo()`.
2. **`main/main.c`** — QuickJS memory limit computed from actual free PSRAM
   at boot (free − 1MB headroom) instead of a hardcoded, unreachable 4MB.
3. **`sdkconfig.defaults`** — fixed a self-contradictory PSRAM config (it set
   both `SPIRAM_USE_MALLOC` and `SPIRAM_USE_CAPS_ALLOC`; CAPS_ALLOC silently
   won) and removed a bogus `CONFIG_SPIRAM_HEAP_SIZE` (not an IDF option).
   Also persisted two manual `sdkconfig` tweaks that regeneration used to
   lose: `CONFIG_ESP_WIFI_IRAM_OPT=n` / `CONFIG_ESP_WIFI_RX_IRAM_OPT=n`
   (without these the IRAM0 bank overflows by ~300B) and
   `CONFIG_ESP_INT_WDT_TIMEOUT_MS=300`. Regenerating `sdkconfig` from
   defaults now reproduces the proven-working config exactly.

Result: the JS heap is the full 4MB PSRAM heap (~3.9MB free at boot, JS limit
~2.9MB), internal SRAM is left for the system, and `m5stack.memInfo()`
exposes PSRAM/internal heap statistics to JS.

### Why bank switching (esp_himem) is DISABLED — do not re-enable blindly
The original plan was `CONFIG_SPIRAM_BANKSWITCH_ENABLE=y` + an `esp_himem`
self-test to reach the "extra" 4MB. Two findings killed that:

1. **This chip is 4MB** (above) — there is nothing beyond the 4MB window.
2. **ESP-IDF v5.3 bug — the reservation does not actually shrink the heap.**
   `esp_psram.c` subtracts `esp_himem_reserved_area_size()` from
   `regions_to_heap[].size` — but `.size` is only used for the
   "Adding pool of ...K" log line. The heap is registered with
   `heap_caps_add_region_with_caps(start, .vaddr_end)`, and `.vaddr_end` is
   **never adjusted**. The PSRAM heap therefore spans the full 4MB
   *including* the 256KB himem window. Any `esp_himem_map()` remaps MMU
   banks underneath live heap blocks.

   This was proven on hardware: a boot-time self-test that wrote patterns
   through the himem window corrupted heap free-list metadata and crash-looped
   the device — `assert failed: insert_free_block tlsf.c:358` during
   `JS_NewContext` (the first PSRAM-heap realloc after the corruption).
   With bank switching disabled and no `esp_himem_*` calls linked in, the
   weak `esp_himem_reserved_area_size()` stub (returns 0) is used and the
   full 4MB is safely available to the heap.

If a genuine 8MB Fire is ever obtained on a fixed IDF (one where
`esp_psram_extram_add_to_heap_allocator()` honors the reservation, i.e.
`.vaddr_end` is shrunk too), bank switching can be revisited:
`CONFIG_SPIRAM_BANKSWITCH_ENABLE=y` + `CONFIG_SPIRAM_BANKSWITCH_RESERVE=8`,
then the `esp_himem_alloc/alloc_map_range/map/unmap` API (32KB granularity,
only RESERVE blocks mapped at once, never while flash cache is disabled).
Until then: **keep it off.**

### Verifying on hardware
Boot log contains: `js-mem: ==== memory map ====` → `PSRAM: 4194304 bytes
physical (fully mapped, no bank switching)` → `PSRAM heap: 4194304 total, ...`
→ QuickJS limit logged from free PSRAM. No `esp_himem: Initialized` line
(bank switching off). From JS: `m5stack.memInfo()`.
