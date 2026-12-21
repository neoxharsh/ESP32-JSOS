# ESP32-JSOS (M5Stack Fire QuickJS OS) — Development & API Manual

> **Living document rule:** Update this manual alongside any code change that adds, modifies, or removes firmware features, JS bindings, launcher/menu UI, partition layout, `sdkconfig` options, or build/flash workflows.

## Table of Contents
1. [Repository Layout & Firmware/App Separation](#1-repository-layout--firmwareapp-separation)
2. [Target Hardware (M5Stack Fire)](#2-target-hardware-m5stack-fire)
3. [Partition Table & Memory](#3-partition-table--memory)
4. [Build, Flash, OTA & Provisioning](#4-build-flash-ota--provisioning)
5. [Boot Launcher (`apps/main.js`) & App Lifecycle](#5-boot-launcher-appsmainjs--app-lifecycle)
6. [JavaScript API Reference & Examples](#6-javascript-api-reference--examples)
   - [`m5stack` & `console`](#61-m5stack--console)
   - [`display`](#62-display)
   - [`buttons`](#63-buttons)
   - [`neopixel`](#64-neopixel)
   - [`audio`](#65-audio)
   - [`imu` & `mag`](#66-imu--mag)
   - [`power`](#67-power)
   - [`i2c` & `spi`](#68-i2c--spi)
   - [`wifi`](#69-wifi)
   - [`net`](#610-net)
   - [`mqtt`](#611-mqtt)
   - [`ble`](#612-ble)
   - [`time`](#613-time)
   - [`fs` & `sd`](#614-fs--sd)
   - [`settings`](#615-settings)
   - [`watchdog` & `temp`](#616-watchdog--temp)
   - [`crypto`](#617-crypto)
   - [`timers` (`setTimeout` / `setInterval`) & `service`](#618-timers--service)
7. [HTTP Web API & TCP REPL Reference](#7-http-web-api--tcp-repl-reference)
8. [Key `sdkconfig.defaults` Decisions](#8-key-sdkconfigdefaults-decisions)
9. [Dynamic Native C Modules (`loadNative`)](#9-dynamic-native-c-modules-loadnative)
10. [Changelog & Pending Work](#10-changelog--pending-work)

---

## 1. Repository Layout & Firmware/App Separation

- `m5stack-quickjs/` — ESP-IDF v5.3 firmware project (`m5stack-quickjs`)
  - `main/` — C firmware, QuickJS engine, hardware drivers, HTTP server, mDNS, REPL
  - `apps/` — JavaScript OS shell (`main.js`) and standalone apps (`.js`), packaged strictly separately from the firmware binary
  - `dist/` — Release artifacts kept in Git (`bootloader.bin`, `partition-table.bin`, `m5stack-quickjs.bin`, `storage.bin`, `ota_data_initial.bin`); **never** store Wi-Fi credentials or secrets in `apps/`, `dist/`, or tracked files
  - `partitions.csv` — 16 MB flash partition table
  - `sdkconfig.defaults` — Persisted IDF configuration (PSRAM, lwIP, IRAM, mbedTLS, BLE)
- `SESSION_HANDOFF.md` — Session-to-session status and historical debugging notes

### Strict Firmware / App Separation
- `m5stack-quickjs.bin` contains **no embedded JS apps**.
- `m5stack-quickjs/main/CMakeLists.txt` stages `apps/` and generates `build/storage.bin` via `fatfs_create_spiflash_image(storage ...)`:
  - `apps/main.js` -> `/storage/main.js` (boot launcher)
  - Subfolders `apps/<dir>/*.js` (`hardware/`, `media/`, `tools/`, `visuals/`, `web/`) -> `/storage/apps/<dir>/<name>.js` (and any loose `apps/*.js` -> `/storage/apps/<name>.js`)
- Built binaries must be copied into `m5stack-quickjs/dist/` before committing release artifacts.

---

## 2. Target Hardware (M5Stack Fire)

Verified hardware profile on the target unit:
- **MCU:** ESP32-D0WDQ6 (rev v1.0), 160 MHz CPU
- **Flash:** 16 MB SPI flash (`c8:4018`, `DIO`, 40 MHz)
- **PSRAM:** 4 MB quad PSRAM (`CONFIG_SPIRAM=y`, `CONFIG_SPIRAM_USE_CAPS_ALLOC=y`, bank switching disabled)
- **Display:** ILI9342C / ILI9341 320x240 SPI (`MOSI=23`, `SCLK=18`, `CS=14`, `DC=27`, `RST=33`, `BL=32`); built-in 5x7 font (`scale=1`: `glyph_w=5`, `glyph_h=7`, `advance=5`)
- **Buttons:** `KEY_A = GPIO39`, `KEY_B = GPIO38`, `KEY_C = GPIO37` (active LOW)
- **NeoPixel Bar:** `GPIO15`, 10 SK6812 LEDs, default wire color order **`GRB`**, RMT TX @ 10 MHz (`T0H=300ns`, `T0L=900ns`, `T1H=900ns`, `T1L=300ns`, reset `280us`), push-pull output
- **Audio:** Speaker DAC1 on `GPIO25`, Mic ADC1_CH6 on `GPIO34`
- **I2C Bus:** `SDA=21`, `SCL=22` @ 100 kHz (`0x10` BMM150 mag, `0x6C` SH200Q IMU, `0x75` IP5306 PMIC)
- **microSD (SPI2 shared with LCD):** `CS=4`, `SCK=18`, `MISO=19`, `MOSI=23`

---

## 3. Partition Table & Memory

`m5stack-quickjs/partitions.csv`:

| Name | Type / SubType | Offset | Size | Purpose |
| --- | --- | --- | --- | --- |
| `nvs` | `data/nvs` | `0x009000` | `0x6000` (24 KB) | Wi-Fi driver NVS + `"wifi_cfg"` credential fallback |
| `phy_init` | `data/phy` | `0x00f000` | `0x1000` (4 KB) | PHY RF calibration |
| `factory` | `app/factory` | `0x010000` | `3M` | Default firmware binary (`m5stack-quickjs.bin`) |
| `storage` | `data/fat` | `0x310000` | `2M` | FAT+WL filesystem mounted at `/storage` (`storage.bin`) |
| `otadata` | `data/ota` | `0x510000` | `0x2000` (8 KB) | Active OTA slot selector (`ota_data_initial.bin`) |
| `ota_0` | `app/ota_0` | `0x520000` | `2.5M` (`0x280000`) | Web OTA slot 0 |
| `ota_1` | `app/ota_1` | `0x7A0000` | `2.5M` (`0x280000`) | Web OTA slot 1 |

QuickJS runtime heap uses `JS_NewRuntime2(&js_mem_quickjs_malloc_funcs, NULL)` (PSRAM-first with internal fallback, leaving 1 MB PSRAM headroom).

---

## 4. Build, Flash, OTA & Provisioning

### 4.1 Build
```bash
cd m5stack-quickjs
source ~/.espressif/python_env/idf5.3_py3.13_env/bin/activate
source ~/esp-idf/export.sh
idf.py build
cp -f build/m5stack-quickjs.bin dist/m5stack-quickjs.bin
cp -f build/storage.bin dist/storage.bin
```

Inspect `dist/storage.bin` cleanly in `/tmp`:
```bash
(cd /tmp && mkdir -p fatfs_chk && cd fatfs_chk && \
  ~/.espressif/python_env/idf5.3_py3.13_env/bin/python \
  ~/esp-idf/components/fatfs/fatfsparse.py --wl-layer enabled \
  /home/neoxharsh/Projects/ESP32-JSOS/m5stack-quickjs/dist/storage.bin)
```

### 4.2 USB Serial Flash (`115200` baud, Flash-Chip Latch Workaround)
Avoid running `--after hard_reset` immediately before `write_flash` (can latch the SPI flash chip on this unit):
```bash
cd m5stack-quickjs
source ~/.espressif/python_env/idf5.3_py3.13_env/bin/activate

# Probe without exiting stub:
python -m esptool --chip esp32 -p /dev/ttyUSB0 -b 115200 --after no_reset flash_id

# Flash firmware only (to factory @ 0x10000):
python -m esptool --chip esp32 -p /dev/ttyUSB0 -b 115200 --before no_reset --after hard_reset \
  write_flash --verify --flash_mode dio --flash_size 16MB --flash_freq 40m \
  0x10000 dist/m5stack-quickjs.bin

# Full flash (all partitions):
python -m esptool --chip esp32 -p /dev/ttyUSB0 -b 115200 --before no_reset --after hard_reset \
  write_flash --verify --flash_mode dio --flash_size 16MB --flash_freq 40m \
  0x1000 dist/bootloader.bin 0x8000 dist/partition-table.bin \
  0x10000 dist/m5stack-quickjs.bin 0x310000 dist/storage.bin 0x510000 dist/ota_data_initial.bin
```
If the board is unresponsive right after `Hard resetting via RTS pin...`, unplug USB for 20-30 s and replug.

### 4.3 Wi-Fi OTA & App Upload
- **OTA via Web UI:** Open `http://m5fire.local/`, choose `m5stack-quickjs.bin`, click **Upload & flash** (`POST /api/ota`).
- **OTA via `curl`:**
  ```bash
  curl -sS --data-binary @m5stack-quickjs/dist/m5stack-quickjs.bin http://m5fire.local/api/ota
  ```
- **Note after first OTA:** `otadata` switches from `factory` to `ota_0`/`ota_1`. If you later flash `0x10000` over USB, also flash `0x510000 dist/ota_data_initial.bin`.
- **Upload JS files over Wi-Fi** (always chain with `&&` and allow enough timeout so `/api/reboot` never interrupts a FAT write):
  ```bash
  # Boot launcher (/storage/main.js):
  curl -sS --max-time 25 --data-binary @m5stack-quickjs/apps/main.js "http://m5fire.local/api/upload?path=&name=main.js" && \
  curl -sS --max-time 6 -X POST "http://m5fire.local/api/reboot"

  # App (/storage/apps/my_app.js):
  curl -sS --max-time 25 --data-binary @m5stack-quickjs/apps/progress.js "http://m5fire.local/api/upload?path=apps&name=progress.js"
  ```

### 4.4 Wi-Fi Provisioning & mDNS (`m5fire.local`)
- SoftAP is always active (`APSTA` mode): SSID `M5Stack-QuickJS`, pass `quickjs123`, IP `192.168.4.1`, `WIFI_PS_NONE`.
- STA credentials in `/storage/wifi.json` (`{"ssid":"...","pass":"...","tz":330}`) are mirrored to NVS `"wifi_cfg"` so they persist across `storage.bin` re-flashes (`POST /api/wifi/forget` clears both).
- Serial `PUT`: `PUT <relpath> <len>\n` + raw bytes at `115200` baud (`dtr=False, rts=False`).
- mDNS (`js_mdns.c`): RFC 6762 responder on `224.0.0.251:5353` (`IP_MULTICAST_IF` bound to STA IP). Linux clients require `avahi-daemon` running (`sudo systemctl enable --now avahi-daemon`).

---

## 5. Boot Launcher (`apps/main.js`) & App Lifecycle

Every JS app registers a frame callback with `m5stack.setLoop(fn)` (runs every ~16 ms in `app_loop()`, with `js_watchdog_beat()`, `js_settings_tick()`, and `js_repl_poll()`).
- Apps live in category subfolders directly on flash (`/storage/apps/hardware/`, `/storage/apps/media/`, `/storage/apps/tools/`, `/storage/apps/visuals/`, `/storage/apps/web/`, plus any user-created `/storage/apps/<dir>/`). Loose `/storage/apps/*.js` files are grouped under **Other**.
- `apps/main.js` scans `/storage/apps/` dynamically on boot via `fs.list("apps")` and `fs.list("apps/" + dir)` and renders folders and apps straight from flash (adding a new folder in Web IDE or Files tab immediately appears as a folder in the launcher). **A** opens folder / runs app / returns via `..`, **B/C** scroll, **hold B for 1 s** inside any running app returns to the folder.
- Because `js_run_app()` evaluates modules with `JS_EVAL_TYPE_MODULE` (isolated top-level scope), `apps/main.js` exports `globalThis.m5osRunApp(app)` and `globalThis.m5osBackToMenu()` so the Web IDE (`Save & Run` / `Menu`) and REPL can launch folder apps cleanly while preserving the hold-B exit hook. `js_m5stack_run_app()` in `main.c` also resolves bare names (e.g. `bootApp = "fire"`) by searching 1 subfolder deep inside `/storage/apps/<dir>/<name>.js`.
- Header shows `YYYY-MM-DD HH:MM:SS` (`----/--/-- --:--:--` until NTP sync); footer (`y = 220`) shows `IP: <sta_ip> | m5fire.local | AP: 192.168.4.1` (green) or `WiFi: offline | AP: 192.168.4.1` (orange).

Minimal app skeleton:
```javascript
import { drawHeader, drawFooter } from "ui";
var x = 160;
m5stack.setLoop(function () {
    display.clear(display.BLACK);
    if (buttons.isPressed(buttons.keys.KEY_A)) x -= 2;
    if (buttons.isPressed(buttons.keys.KEY_C)) x += 2;
    drawHeader("DEMO");
    display.fillCircle(x, 120, 12, display.CYAN);
    drawFooter("A:Left  C:Right  B(hold):Exit");
    display.flush();
});
```

### 5.1 ES6 Modules (`/storage/lib/` & `/sd/lib/`)
`js_module_loader_init()` (`js_app_loader.c`) registers `JS_SetModuleLoaderFunc` so apps can share code using standard ES `import` / `export` syntax:
- Bare specifier (`import { rotY } from "math"`) or `lib/` prefix (`"lib/math"`) resolves to `/storage/lib/math.js` (and falls back to `/sd/lib/math.js` if microSD is mounted).
- Relative specifier (`"./helper"` / `"../shared/foo"`) resolves relative to the importing file's directory.
- Absolute specifier (`"/storage/..."` / `"/sd/..."`) resolves directly on VFS (auto-appends `.js` if omitted).
- Loaded modules are cached per runtime in QuickJS (`loaded_modules`); edit modules in the Web IDE's `lib (/storage/lib)` folder and reboot when iterating on shared libs.

Built-in `/storage/lib/` starter modules (staged from `m5stack-quickjs/lib/` into `storage.bin`):
- `math.js`: `clamp`, `lerp`, `mapRange`, `deg2rad`, `rad2deg`, `vec3`, `add3`, `sub3`, `dot3`, `cross3`, `norm3`, `rotX`, `rotY`, `rotZ`, `project3D`, `stats(arr)`, `easeInOutQuad`.
- `ui.js`: `rgb565(r,g,b)`, `drawHeader(title, right?, bg?, fg?)`, `drawFooter(hint, bg?, fg?)`, `drawBar(x,y,w,h,pct,fg?,bg?,border?)`, `drawSparkline(x,y,w,h,arr,color?,minV?,maxV?)`.
- `led_impact.js`: `createWallImpact(opts)` (`hit`, `update`, `sideColor565`, `drawArenaFrame`, `toggleFlip`, `clear`) for directional M5Stack Fire SK6812 side-bar wall impacts with exponential decay.
- Examples: `apps/visuals/cube3d.js`, `apps/visuals/ball.js`, `apps/visuals/balls.js`, `apps/tools/sysmon.js`, `apps/media/easing_leds.js`.

---

## 6. JavaScript API Reference & Examples

### 6.1 `m5stack` & `console`
| Function | Description |
| --- | --- |
| `m5stack.millis()` | Milliseconds since boot (`int32`). |
| `m5stack.setLoop(fn)` | Register the per-frame callback (~60 FPS target, 16 ms tick). |
| `m5stack.gc()` | Trigger QuickJS garbage collection immediately. |
| `m5stack.runApp(name)` | Load & execute `/storage/apps/<name>.js` (falls back to `/storage/<name>.js`); returns `bool`. |
| `m5stack.memInfo()` | Returns `{ psramTotal, psramHeapTotal, psramHeapFree, psramHeapMinFree, internalTotal, internalFree }`. |
| `console.log(...args)` | Print to serial log ring buffer (and active TCP REPL output). |
| `console.error(...args)` | Same as `console.log`. |

Example:
```javascript
var info = m5stack.memInfo();
console.log("PSRAM free:", info.psramHeapFree, "Internal free:", info.internalFree);
m5stack.gc();
```

---

### 6.2 `display`
Colors are 16-bit RGB565 integers. Built-in constants on `display`:
- `display.width` (`320`), `display.height` (`240`)
- `display.BLACK` (`0x0000`), `display.WHITE` (`0xFFFF`), `display.RED` (`0xF800`), `display.GREEN` (`0x07E0`), `display.BLUE` (`0x001F`), `display.YELLOW` (`0xFFE0`), `display.CYAN` (`0x07FF`)

| Function | Description |
| --- | --- |
| `display.clear([color])` | Fill framebuffer with RGB565 `color` (default `0x0000`). |
| `display.fillRect(x, y, w, h, color)` | Draw filled rectangle (`display.fillRectangle` is an alias). |
| `display.fillCircle(cx, cy, r, color)` | Draw filled circle. |
| `display.setPixel(x, y, color)` | Set a single pixel. |
| `display.drawLine(x0, y0, x1, y1, color)` | Bresenham line. |
| `display.drawCircle(cx, cy, r, color)` | Circle outline. |
| `display.setTextSize(scale)` | Set text scale `1..8` (5x7 bitmap font; default is `2`). |
| `display.setText(x, y, text, color)` | Draw ASCII string into framebuffer (`\n` advances line). |
| `display.drawImage(src, x?, y?, maxW?, maxH?, fit?)` | Decode JPEG (baseline/progressive), PNG, BMP, or GIF (`src` = file path, `ArrayBuffer`, or `TypedArray`) and blit into framebuffer -> `{ ok, w, h, drawnW, drawnH, error? }`. |
| `display.flush()` | Stream PSRAM framebuffer to the LCD over SPI DMA. |
| `display.flushRect(x, y, w, h)` | Stream only a sub-rectangle `(x, y, w, h)` from PSRAM framebuffer to LCD over SPI DMA (ideal for 30+ FPS partial updates). |

Example:
```javascript
display.clear(display.BLACK);
display.fillRect(10, 10, 300, 36, display.BLUE);
display.setTextSize(2);
display.setText(20, 20, "Hello M5OS", display.WHITE);
display.drawCircle(160, 140, 40, display.YELLOW);
display.flush();

// Draw an image from storage/SD or an ArrayBuffer:
var res = display.drawImage("photo.jpg", 0, 0, 320, 240);
if (res.ok) display.flush();
```

---

### 6.3 `buttons`
Key IDs on `buttons.keys`: `KEY_A` (`0`), `KEY_B` (`1`), `KEY_C` (`2`).

| Function | Description |
| --- | --- |
| `buttons.isPressed(key)` | `true` while button `0\|1\|2` is held down. |
| `buttons.wasPressed(key)` | `true` once on press edge (note: updates internal `last` state — do not combine with `wasReleased(key)` on the same key in one frame; use `isPressed(key)` when tracking both edges). |
| `buttons.wasReleased(key)` | `true` once on release edge (note: updates internal `last` state). |
| `buttons.readAll()` | Returns `[aBool, bBool, cBool]` current states. |

Example:
```javascript
m5stack.setLoop(function () {
    if (buttons.wasPressed(buttons.keys.KEY_A)) console.log("A clicked");
    if (buttons.wasReleased(buttons.keys.KEY_C)) console.log("C released");
    var st = buttons.readAll(); // [A, B, C]
});
```

---

### 6.4 `neopixel`
Default Fire bar: `GPIO15`, `10` LEDs, wire color order `"GRB"`.

| Function | Description |
| --- | --- |
| `neopixel.setup(gpio, num, brightness?, openDrain?)` | Initialize RMT strip (`brightness` `0..255`, default `255`; `openDrain` default `0`). |
| `neopixel.setPixel(i, r, g, b)` | Set pixel `i` RGB (`0..255`) in buffer. |
| `neopixel.fill(r, g, b)` | Set all pixels to `(r, g, b)`. |
| `neopixel.clear()` | Zero the buffer (call `show()` to blank LEDs). |
| `neopixel.show()` | Transmit buffer (`true` sent, `false` if previous frame still transmitting — non-blocking). |
| `neopixel.count()` | Configured pixel count. |
| `neopixel.brightness(0..255)` | Update global brightness multiplier. |
| `neopixel.colorOrder(order?)` | Get current order (e.g. `"GRB"`) or set a permutation of `R,G,B`. |
| `neopixel.progress(pct, r?, g?, b?, bgR?, bgG?, bgB?)` | Lazy-inits Fire bar (`GPIO15`, `10` LEDs) if needed, draws `0..100%` bar with sub-pixel edge blending, and transmits immediately (`bool`). |

Example:
```javascript
// Quick progress bar (no setup() call required):
neopixel.progress(65, 0, 200, 120, 8, 8, 20);

// Or manual pixel control:
neopixel.setup(15, 10, 140);
neopixel.clear();
neopixel.setPixel(0, 255, 0, 0);   // red
neopixel.setPixel(1, 0, 255, 0);   // green
neopixel.setPixel(2, 0, 0, 255);   // blue
neopixel.show();
```

---

### 6.5 `audio`
Speaker on DAC1 (`GPIO25`), Mic on ADC1_CH6 (`GPIO34`).

| Function | Description |
| --- | --- |
| `audio.setup(rateHz)` | Configure DAC sample rate (`1000..44100`, default `22050`); returns `bool`. |
| `audio.tone(freqHz, ms?)` | Play sine tone (`1..8000` Hz; `ms=0`/omitted plays until `stop()`); returns `bool`. |
| `audio.stop()` | Stop active tone and/or WAV playback. |
| `audio.playing()` | `true` if tone or WAV playback is active. |
| `audio.volume(0..255)` | Set tone/playback amplitude. |
| `audio.micRead()` | Single raw 12-bit ADC mic sample (`-1` if recorder active). |
| `audio.micLevel()` | Peak-to-peak mic swing over 16 samples (`-1` if recorder active). |
| `audio.recordStart(file?, rateHz?, maxSeconds?, shift?)` | Record 8-bit mono WAV (`file` default `/storage/record.wav`, `rateHz` `8000..22050` def `11025`, `maxSeconds` `1..120` def `30`, `shift` `0..8` def `4`). |
| `audio.recordStop()` | Request recorder task to finalize WAV header and stop. |
| `audio.recording()` | `true` while recording task is active. |
| `audio.recordLevel()` | Peak deviation `0..100` while recording (`-1` when idle). |
| `audio.recordInfo()` | Returns `{ recording, file, samples, seconds, rate }`. |
| `audio.playWav(file)` | Stream 8-bit PCM WAV from `/storage/<file>` (or absolute path) to DAC; returns `bool`. |

Example:
```javascript
audio.volume(120);
audio.tone(880, 200);
// Record 5 s at 11025 Hz:
audio.recordStart("clip.wav", 11025, 5, 4);
// Later: audio.recordStop(); audio.playWav("clip.wav");
```

---

### 6.6 `imu` & `mag`
| Module & Function | Description |
| --- | --- |
| `imu.setup(addr?)` | Init 6-axis IMU (auto-detects SH200Q `@0x6C`, MPU6886/MPU6050 `@0x68`/`0x69`); returns `bool`. |
| `imu.read()` | Returns `{ ax, ay, az, gx, gy, gz, temp }` (accel in `g` ±8g, gyro in `deg/s` ±2000, temp in °C). |
| `imu.whoami()` | Raw WHOAMI register byte (`-1` if uninitialized). |
| `mag.setup(addr?)` | Init BMM150 3-axis magnetometer (default `0x10`); returns `bool`. |
| `mag.read()` | Returns `{ x, y, z }` raw signed counts. |
| `mag.whoami()` | BMM150 chip ID (`0x32` when ok, `-1` if not setup). |
| `mag.status()` | Returns `{ addr, chipId, powerBit?, opMode?, drdy?, repXY?, repZ? }`. |

Example:
```javascript
if (imu.setup()) {
    var m = imu.read();
    console.log("accel:", m.ax.toFixed(2), m.ay.toFixed(2), m.az.toFixed(2));
}
if (mag.setup()) {
    var b = mag.read();
    console.log("mag:", b.x, b.y, b.z);
}
```

---

### 6.7 `power`
Reads IP5306 PMIC over I2C (`0x75`).

| Function | Description |
| --- | --- |
| `power.status()` | Returns `{ ok, level, charging, full, raw0, raw1, raw2, rawLevel }`. |
| `power.level()` | Coarse battery percentage `100\|75\|50\|25\|0` (`-1` on I2C failure). |
| `power.isCharging()` | `bool` — USB charging active. |
| `power.isFull()` | `bool` — battery charge complete. |

Example:
```javascript
var p = power.status();
if (p.ok) console.log("Battery:", p.level + "% charging=" + p.charging);
```

---

### 6.8 `i2c` & `spi`
| Module & Function | Description |
| --- | --- |
| `i2c.setup(sda, scl, freqHz?)` | Reconfigure shared I2C bus (default `SDA=21, SCL=22, 100000 Hz`). |
| `i2c.scan()` | Returns array of 7-bit acknowledged addresses (`0x03..0x77`). |
| `i2c.read8(addr, reg)` | Read unsigned 8-bit register (throws on NACK). |
| `i2c.write8(addr, reg, val)` | Write 8-bit register; returns `true`. |
| `i2c.read16(addr, reg)` | Read big-endian signed 16-bit register. |
| `i2c.write16(addr, reg, val)` | Write big-endian 16-bit register; returns `true`. |
| `i2c.readBytes(addr, reg, len)` | Burst read (`len <= 512`) -> `[b0, b1, ...]`. |
| `i2c.writeBytes(addr, reg, [bytes])` | Burst write byte array; returns `true`. |
| `spi.setup({mosi, miso?, sclk, cs, hz?, mode?, host?})` | Configure generic SPI master (`hz` def `1000000`, `mode` def `0`, `host` def `3` = `SPI3_HOST`). |
| `spi.transfer(txArray, rxLen?)` | Full-duplex transfer (`<= 4096` bytes); returns `[rxBytes...]`. |
| `spi.write(txArray)` | Write-only SPI transfer; returns `true`. |
| `spi.close()` | Free SPI device and bus. |

Example:
```javascript
console.log("I2C devices:", i2c.scan().map(function (a) { return "0x" + a.toString(16); }));

spi.setup({ mosi: 23, miso: 19, sclk: 18, cs: 5, hz: 1000000 });
var rx = spi.transfer([0x9F, 0x00, 0x00, 0x00], 4);
spi.close();
```

---

### 6.9 `wifi`
| Function | Description |
| --- | --- |
| `wifi.startScan()` | Trigger async AP scan; returns `true`. |
| `wifi.scanBusy()` | `true` while scan is running. |
| `wifi.scanResults()` | Returns `[{ ssid, rssi, auth, channel, bssid }]` (up to 20 APs) or `null` if scanning/empty. |
| `wifi.connect(ssid, pass?)` | Connect STA asynchronously (`pass` optional for open networks); returns `bool`. |
| `wifi.disconnect()` | Disconnect STA; returns `true`. |
| `wifi.status()` | Returns `{ state, ssid, ip, rssi, channel }` (`state`: `"idle"\|"connecting"\|"connected"\|"failed"`). |
| `wifi.ip()` | Current STA IPv4 string (or `""` if offline). |
| `wifi.saveConfig(ssid, pass?, tz?)` | Save STA credentials to `/storage/wifi.json` and NVS `"wifi_cfg"`; returns `bool`. |
| `wifi.loadConfig()` | Returns `{ ssid, tz, hasPass }` or `null`. |
| `csi.start(probeHz?)` | Enable 52-subcarrier Wi-Fi CSI capture + optional gateway ICMP probe (`probeHz` def `25`, `0..50`). |
| `csi.stop()` | Stop CSI capture + gateway probe task; returns `true`. |
| `csi.active()` | `true` while CSI capture is active. |
| `csi.stats()` | Returns `{ active, count, rateHz, rssi, channel, hasTargetMac }`. |
| `csi.readAmps()` | Pop oldest unread normalized 52-subcarrier float array (`null` if queue empty). |

Example:
```javascript
var st = wifi.status();
if (st.state === "connected") console.log("Connected:", st.ssid, st.ip, st.rssi);
```

---

### 6.10 `net`
Supports both HTTP and HTTPS (mbedTLS + Mozilla CA bundle in PSRAM).

| Function | Description |
| --- | --- |
| `net.get(url, timeoutMs?)` | HTTP/HTTPS GET -> `{ ok, status, body, bytes, ms, error }`. |
| `net.getBytes(url, timeoutMs?, maxBytes?)` | HTTP/HTTPS binary GET -> `{ ok, status, data (ArrayBuffer), bytes, ms, error }` (`maxBytes` def `512 KB`, max `1 MB`). |
| `net.download(url, path, timeoutMs?, maxBytes?)` | Stream HTTP/HTTPS response directly to `/storage/<path>` (or absolute `/sd/...`) -> `{ ok, status, path, bytes, ms, error }`. |
| `net.post(url, body, contentType?, timeoutMs?)` | HTTP/HTTPS POST -> `{ ok, status, body, bytes, ms, error }` (`contentType` def `"application/octet-stream"`). |
| `net.getJSON(url, timeoutMs?)` | GET + `JSON.parse(body)` -> `{ ok, data, status, ms, error }`. |
| `net.tcping(host, port?, timeoutMs?)` | TCP connect probe (`port` def `80`, `timeoutMs` def `3000`) -> `{ ok, ms, error }`. |

Example:
```javascript
var res = net.getJSON("https://api.open-meteo.com/v1/forecast?latitude=22.3072&longitude=73.1812&current_weather=true", 8000);
if (res.ok && res.data) {
    console.log("Temp:", res.data.current_weather.temperature);
}

var pic = net.getBytes("https://picsum.photos/320/240", 12000);
if (pic.ok && pic.data) {
    display.clear(0);
    display.drawImage(pic.data, 0, 0, 320, 240);
    display.flush();
}
```

---

### 6.11 `mqtt`
| Function | Description |
| --- | --- |
| `mqtt.setup(broker, port?, clientId?, user?, pass?)` | Connect MQTT client (`port` def `1883`; accepts host or `mqtt://`/`mqtts://` URI); returns `bool`. |
| `mqtt.status()` | Returns `{ connected, broker, port, dropped }`. |
| `mqtt.subscribe(topic, qos?)` | Subscribe (`qos` def `0`); returns msg id (`>= 0`) or `-1`/`false`. |
| `mqtt.unsubscribe(topic)` | Unsubscribe; returns msg id. |
| `mqtt.publish(topic, payload, retain?)` | Publish message; returns msg id or `-1`. |
| `mqtt.poll()` | Pop next queued message `{ topic, payload }` or `null` (queue depth `8`). |
| `mqtt.stop()` | Stop and destroy MQTT client; returns `true`. |

Example:
```javascript
mqtt.setup("test.mosquitto.org", 1883, "m5fire-demo");
mqtt.subscribe("m5fire/cmd");
m5stack.setLoop(function () {
    var msg = mqtt.poll();
    if (msg) console.log(msg.topic, "->", msg.payload);
});
```

---

### 6.12 `ble`
NimBLE central stack (lazy-initialized on first `ble.init()` / `ble.startScan()` / `ble.connect()`).

| Function | Description |
| --- | --- |
| `ble.init()` | Bring up NimBLE stack; returns `bool`. |
| `ble.ready()` | `true` once NimBLE host synced. |
| `ble.startScan(ms?)` | Start GAP discovery (`ms` default `5000`, `0` = continuous); returns `bool`. |
| `ble.scanBusy()` | `true` while scanning. |
| `ble.stopScan()` | Cancel active scan; returns `true`. |
| `ble.scanResults()` | Returns `[{ address, addrType, rssi, name }]` (up to 32) or `null`. |
| `ble.connect("AA:BB:CC:DD:EE:FF", addrType?)` | Connect to BLE address (`addrType`: `0`=public, `1`=random, auto-detected if scanned); auto-discovers all GATT characteristics; returns `bool`. |
| `ble.disconnect()` | Terminate active BLE connection; returns `true`. |
| `ble.status()` | Returns `{ state, address, discovered, discovering, chars }`. |
| `ble.discoveryBusy()` | `true` while GATT characteristic discovery is in progress. |
| `ble.characteristics()` | Returns `[{ uuid, handle, properties }]` for all discovered characteristics. |
| `ble.write(uuid, data, noResp?)` | Write `Uint8Array` / `ArrayBuffer` / `Array` / `string` to 16-bit (`"ae01"`) or 128-bit UUID; returns `bool`. |
| `ble.read(uuid)` / `ble.readResult()` | Initiate async GATT read and poll resulting `ArrayBuffer` (`null` until ready). |
| `ble.subscribe(uuid)` / `ble.notifications()` | Enable CCCD notifications and drain queued `{ handle, data }` packets. |

Example:
```javascript
ble.startScan(4000);
m5stack.setLoop(function () {
    if (!ble.scanBusy()) {
        var devs = ble.scanResults() || [];
        console.log("BLE found:", devs.length);
    }
});
```

---

### 6.13 `time`
`js_time_auto_sync()` runs on `IP_EVENT_STA_GOT_IP`, copies `ntpServer`, and retries up to 4 times with backoff (`0`, `3000`, `8000`, `20000` ms, `6000` ms timeout each).

| Function | Description |
| --- | --- |
| `time.now()` | Returns `{ epoch, y, mo, d, h, mi, s, wd }` (local time; `wd` `0 = Sun`). |
| `time.epoch()` | UTC Unix timestamp in seconds (`int64`). |
| `time.set(y, mo, d, h, mi, s)` | Set local system clock manually; returns `true`. |
| `time.tz(minutes?)` | Get or set UTC offset in minutes (`-720..840`, e.g. `330` for UTC+5:30). |
| `time.sync(server?, timeoutMs?)` | Blocking SNTP sync (`server` def `"pool.ntp.org"`, `timeoutMs` def `3000`) -> `{ ok, epoch, error }`. |

Example:
```javascript
time.tz(330); // UTC+5:30
var t = time.now();
console.log(t.y + "-" + t.mo + "-" + t.d, t.h + ":" + t.mi + ":" + t.s);
```

---

### 6.14 `fs` & `sd`
`fs` targets internal `/storage` (relative paths expand to `/storage/<path>`). `sd` targets `/sd` (requires `sd.mount()`).

| `fs` Function | `sd` Function | Description |
| --- | --- | --- |
| — | `sd.mount()` | Mount microSD card at `/sd`; returns `bool`. |
| — | `sd.unmount()` | Unmount `/sd`; returns `bool`. |
| — | `sd.mounted()` | `true` if `/sd` is mounted. |
| — | `sd.info()` | Returns `{ totalMB, freeMB }` or `null`. |
| `fs.readText(path)` | `sd.readText(path)` | Read text file (max 256 KB on `fs`) -> string or `null`. |
| `fs.writeText(path, str)` | `sd.writeText(path, str)` | Write/overwrite text file -> `bool`. |
| `fs.appendText(path, str)` | — | Append string to file -> `bool`. |
| `fs.exists(path)` | `sd.exists(path)` | Check file/dir existence -> `bool`. |
| `fs.remove(path)` | `sd.remove(path)` | Delete file or empty dir -> `bool`. |
| `fs.size(path)` | — | File size in bytes (`-1` if missing). |
| `fs.list(dir?)` | `sd.list(dir?)` | List directory -> `[{ name, dir, size }]` or `null`. |
| `fs.mkdir(path)` | `sd.mkdir(path)` | Create directory -> `bool`. |

Example:
```javascript
fs.writeText("notes.txt", "hello flash\n");
console.log(fs.readText("notes.txt"));

if (sd.mount()) {
    console.log("SD info:", JSON.stringify(sd.info()));
    console.log("SD root:", JSON.stringify(sd.list()));
}
```

---

### 6.15 `settings`
Flat JSON store persisted at `/storage/settings.json` (debounced 2 s after `set()`, or immediate via `save()`).
Default keys: `bootApp` (`""`), `autoNtp` (`true`), `ntpServer` (`"pool.ntp.org"`), `volume` (`120`), `ledBrightness` (`140`), `weatherName` (`"Vadodara"`), `weatherLat` (`22.3072`), `weatherLon` (`73.1812`).

| Function | Description |
| --- | --- |
| `settings.get(key)` | Read value by key (`null` if missing). |
| `settings.set(key, val)` | Set number, boolean, or string (schedules debounced save); returns `bool`. |
| `settings.all()` | Return full settings JS object. |
| `settings.save()` | Flush `/storage/settings.json` immediately; returns `true`. |

Example:
```javascript
var city = settings.get("weatherName");
settings.set("volume", 150);
settings.save();
```

---

### 6.16 `watchdog` & `temp`
| Module & Function | Description |
| --- | --- |
| `watchdog.beat()` | Reset the 45 s freeze watchdog timer manually during long JS work. |
| `watchdog.status()` | Returns `{ beats, silentMs, timeoutMs }`. |
| `temp.read()` | Throws `"temp: no temperature sensor on this ESP32 variant (D0WDQ6)"` (classic ESP32 lacks an internal temp sensor). |

Example:
```javascript
var wd = watchdog.status();
console.log("beats:", wd.beats, "timeout:", wd.timeoutMs);
```

---

### 6.17 `crypto`
Hardware RNG (`esp_fill_random`) + `mbedtls` cryptographic primitives (`js_crypto.c`). Data arguments (`data`, `key`, `iv`, `plaintext`) accept strings, `ArrayBuffer`, or TypedArrays (`Uint8Array`).

| Function | Description |
| --- | --- |
| `crypto.randomBytes(len)` | Returns `Uint8Array(len)` (`0..65536`) filled from hardware RNG. |
| `crypto.randomUUID()` | Returns lowercase RFC 4122 v4 UUID string. |
| `crypto.randomFloat([min, ]max)` | Uniform hardware-RNG float in `[0, 1)`, `[0, max)`, or `[min, max)` (53-bit `esp_fill_random`; unlike unseeded boot `Math.random()`). |
| `crypto.randomInt([min, ]max)` | Unbiased hardware-RNG integer in `[0, max)` or inclusive `[min, max]`. |
| `crypto.sha256(data, fmt?)` | SHA-256 digest (`fmt`: `"hex"` default, `"bytes"` `Uint8Array`, `"base64"`). |
| `crypto.sha1(data, fmt?)` | SHA-1 digest (`fmt`: `"hex"`, `"bytes"`, `"base64"`). |
| `crypto.hmacSha256(key, data, fmt?)` | HMAC-SHA256 tag (`fmt`: `"hex"`, `"bytes"`, `"base64"`). |
| `crypto.base64Encode(data, urlSafe?)` | Base64 string (`urlSafe=true` uses `-`/`_` without `=` padding). |
| `crypto.base64Decode(str, asText?)` | Decode standard or URL-safe Base64 -> `Uint8Array` (or UTF-8 string if `asText=true`). |
| `crypto.aesEncrypt(key, iv, plaintext)` | AES-128/192/256-GCM encrypt (`key` = `16/24/32` B) -> `Uint8Array` (`ciphertext \|\| 16B tag`). |
| `crypto.aesDecrypt(key, iv, buf, asText?)` | AES-GCM decrypt + verify 16-byte tag (throws on tamper) -> `Uint8Array` or string. |
| `crypto.totp(secretBase32, epochSec?, digits?, stepSec?)` | RFC 6238 HMAC-SHA1 TOTP string (`6..8` digits; `epochSec` defaults to `time.epoch()`). |

Example:
```javascript
var key = crypto.randomBytes(32);
var iv  = crypto.randomBytes(12);
var ct  = crypto.aesEncrypt(key, iv, "hello m5fire");
console.log("decrypted:", crypto.aesDecrypt(key, iv, ct, true));
console.log("totp:", crypto.totp("JBSWY3DPEHPK3PXP"));
```
See `apps/tools/totp.js`, `apps/tools/cryptobench.js`, and `apps/web/jwtdemo.js`.

---

## 7. HTTP Web API & TCP REPL Reference

### 7.1 HTTP Endpoints (`js_transfer.c`)
Available on `http://m5fire.local/`, STA IP, and `http://192.168.4.1/` (`stack_size = 8192`, `max_open_sockets = 6`, `recv_wait_timeout = 15`, `send_wait_timeout = 15`):

| Method & Route | Description |
| --- | --- |
| `GET /` | Built-in Web IDE, File Manager, Live Console, Screen Mirror & OTA UI (`web_ui.h`) |
| `POST /api/eval` | Evaluate JS snippet on main QuickJS loop (`js_repl_eval_sync`) -> `{ ok, err, output }` |
| `GET /api/screen` | Stream raw `320x240` RGB565 framebuffer (`153,600` B), or `?fmt=rle` for fast PackBits16 RLE |
| `GET /api/list?path=<rel>` | List `/storage/<rel>` (`entries: [{ name, size, dir }]`) |
| `GET /api/download?path=<rel>` | Download file from `/storage` |
| `POST /api/upload?path=<dir>&name=<rel>` | Write raw request body to `/storage/<dir>/<rel>` (auto-creates dirs) |
| `POST /api/delete?path=<rel>` | Delete file or empty directory |
| `POST /api/rename` | Rename/move file under `/storage` |
| `POST /api/mkdir?path=<rel>` | Create directory under `/storage` |
| `GET /api/wifi` / `POST /api/wifi` | Read or save/connect STA credentials |
| `POST /api/wifi/forget` | Erase `/storage/wifi.json` and NVS `"wifi_cfg"` |
| `GET /api/status` | `{ sta, ip, rssi, ssid, tz, saved }` |
| `GET /api/sys` | `{ temp, heapFree, heapMin, psramFree, uptimeMs, partition, resetReason }` |
| `GET /api/logs` | Tail 64-line PSRAM log ring buffer (`?since=<n>`) |
| `GET /api/settings` / `POST /api/settings` | Read or update `/storage/settings.json` |
| `POST /api/cmd` | Hardware control from web UI (LED bar test, etc.) |
| `POST /api/reboot` | Schedule `esp_restart()` |
| `GET /api/ota/status` | `{ ok, current, next }` |
| `POST /api/ota` | Stream `.bin` into next OTA slot and reboot |
| `GET /api/firmware/backup` | Download currently running app partition `.bin` |
| `GET /api/services` | List registered and `/storage/services/*.js` background services |
| `POST /api/services` | Control background service (`{ action: "start"\|"stop"\|"enable"\|"disable"\|"unregister"\|"boot", name }`) |

### 7.2 TCP REPL (`js_repl.c`)
- Port **`3333`**, line-delimited (`\n` / `\r\n`), evaluated on main loop via `js_repl_poll()`. Returns `console.log` output + expression value (or `ERR: ...`); `exit`/`quit` closes session.
```bash
printf 'm5stack.memInfo()\nexit\n' | nc -w 2 m5fire.local 3333
```

---

## 8. Key `sdkconfig.defaults` Decisions

- `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y` + `CONFIG_SPIRAM_USE_CAPS_ALLOC=y`: routes Wi-Fi/lwIP dynamic buffers into PSRAM so internal SRAM stays ~67-69 KB free (preventing `httpd_sock_err: 11`, NTP task OOM, and REPL socket failures).
- `CONFIG_LWIP_MAX_SOCKETS=16`, `CONFIG_LWIP_TCP_SND_BUF_DEFAULT=23040`, `CONFIG_LWIP_TCP_WND_DEFAULT=11520`, `CONFIG_LWIP_TCP_RECVMBOX_SIZE=10`.
- `CONFIG_ESP_WIFI_IRAM_OPT=n`, `CONFIG_ESP_WIFI_RX_IRAM_OPT=n`, `CONFIG_COMPILER_OPTIMIZATION_SIZE=y` (`-Os`): avoids `iram0_0_seg` overflow with NimBLE + display + QuickJS.
- `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y`, `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL=y`, `CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN=16384`, `CONFIG_MBEDTLS_SSL_OUT_CONTENT_LEN=4096`, `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`, `CONFIG_MBEDTLS_HARDWARE_MPI=n`.

---

## 9. Dynamic Native C Modules (`loadNative`)

M5OS supports loading compiled Xtensa `.elf` modules from `/storage/` at runtime via `loadNative("lib/<mod>.elf")` (`espressif/elf_loader` in `main/js_native.c`).

- **Full Guide & Complete Exported Symbol Reference:** [`m5stack-quickjs/native_modules/README.md`](m5stack-quickjs/native_modules/README.md)
- **Mirrored C Headers:** [`m5stack-quickjs/native_modules/include/`](m5stack-quickjs/native_modules/include/)
- **Build & Upload:** `./m5stack-quickjs/native_modules/build_module.sh <mod.c>` → upload `.elf` to `/storage/lib/` (`POST /api/upload?path=lib&name=<mod>.elf`).
- **Export Coverage:** `s_native_syms[]` exports QuickJS core APIs, Display/Image, Buttons, I2C, IMU, Mag, Temp, Power, NeoPixel, Audio, BLE GATT, Wi-Fi, mDNS, Time, Settings, Storage/Watchdog/Logbuf/Mem/OTA/REPL, FreeRTOS/Timer, and single-precision `<math.h>` (plus ESP-IDF & Newlib symbols via `CONFIG_ELF_LOADER_ESPIDF_SYMBOLS=y` and `CONFIG_ELF_LOADER_LIBC_SYMBOLS=y`).

---

## 10. Changelog & Pending Work

### Completed on `main`
- **NeoPixel GRB + `progress()` API:** Fixed default wire color order to `GRB`, added `neopixel.colorOrder()`, `neopixel.progress()`, and `apps/progress.js`.
- **Firmware / Storage Separation & NVS Wi-Fi:** Removed embedded JS apps from firmware (`m5stack-quickjs.bin` + separate FAT+WL `storage.bin` in `dist/`), added NVS `"wifi_cfg"` persistence/fallback and `/api/wifi/forget`.
- **Wi-Fi / Web UI Stability:** Disabled STA/AP modem power-save (`WIFI_PS_NONE`), increased httpd sockets/timeout, routed Wi-Fi/lwIP allocations to PSRAM (`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y`), sized lwIP TCP buffers.
- **HTTPS / TLS Body Capture:** Enabled full Mozilla CA bundle in PSRAM + software MPI and captured HTTP response bodies in `http_ev_cb` (verified with `weather.js`).
- **mDNS (`m5fire.local`):** Updated `js_mdns.c` to emit RFC 6762 compliant responses (`QDCOUNT=0`, multicast to `224.0.0.251:5353` on `IP_MULTICAST_IF`, multi-question + compression support).
- **Launcher UI (`apps/main.js`):** Added `YYYY-MM-DD HH:MM:SS` date/time in top header and bottom IP/AP footer (`IP: <sta_ip> | m5fire.local | AP: 192.168.4.1`).
- **Auto-NTP Reliability (`js_time.c`):** Added local `ntpServer` copy and 4-attempt backoff retry (`0/3/8/20` s, `6` s timeout) on boot/`GOT_IP`.
- **microSD Browser (`apps/sd.js`):** Added SD file/folder navigator, text previewer, and image viewer (`.jpg/.png/.bmp/.gif` using short mount/read/unmount snapshots so SPI2 returns to the LCD each frame).
- **Image Decoding & Web Picture Viewer (`js_image.c`, `js_net.c`, `apps/webimg.js`):** Added `display.drawImage()` (`stb_image` PSRAM decoder supporting JPEG baseline/progressive, PNG, BMP, GIF), `net.getBytes()` / `net.download()`, and `apps/webimg.js` for random HTTPS web photos.
- **Display RGB565 SPI Endianness Fix (`js_display.c`):** Added `__builtin_bswap16` in `js_display_hw_flush()` when filling `g_dma_buf` so `g_fb` native host RGB565 words stream big-endian over SPI (fixes swapped red/green/cyan/photo colors).
- **Folder-Driven App Structure (`apps/<dir>/`, `main.c`, `apps/main.js`):** Reorganized all 35 apps into `/storage/apps/{hardware,media,tools,visuals,web}/`; `apps/main.js` builds menus directly from flash directories via `fs.list`, `main.c` `js_m5stack_run_app()` scans 1 subfolder deep for bare app names, and `main.js` exports `globalThis.m5osRunApp` / `globalThis.m5osBackToMenu` so module-scoped apps launch cleanly from the Web IDE.
- **HTTPD Upload Stack Fix (`js_transfer.c`):** Increased `httpd` `stack_size` from `4096` to `8192`, set `recv_wait_timeout = 15`, and moved `upload_body` buffer off the stack to prevent stack-overflow panics during FatFS+WL writes.
- **Web IDE & REPL Hardening (`web_ui.h`, `js_repl.c`, `js_transfer.c`):** Fixed `js_repl.c` result offset overwrite, `select()` WDT tight-spin, and bind retry; added `url_decode()` (`query_val`) so URL-encoded paths (`apps%2F...`) work across all endpoints, `js_repl_eval_sync()` (`POST /api/eval`), `GET /api/screen?fmt=rle` PackBits16 RLE fast screen mirror, and full-viewport **Editor** tab (collapsible folder tree + `+ File` / `+ Dir`, syntax highlighting, M5OS API auto-complete, line numbers, snippets, find, `m5osRunApp` Save & live hot-run, generous REPL console + live log tail, `320x240` screen mirror, draggable splitters, Side/Bottom shift, Swap, pane collapse & per-pane maximize persisted in `localStorage`).
- **ES6 Module Loader & Libraries (`js_app_loader.c`, `lib/`, `web_ui.h`):** Registered `JS_SetModuleLoaderFunc()` supporting bare (`/storage/lib/` & `/sd/lib/`), `lib/`, relative `./`, and absolute VFS imports; added `/storage/lib/` to Web IDE workspace tree; added `lib/math.js`, `lib/ui.js`, and 3 example apps (`apps/visuals/cube3d.js`, `apps/tools/sysmon.js`, `apps/media/easing_leds.js`).
- **Native `crypto` Module (`js_crypto.c`, `js_crypto.h`):** Exposed hardware RNG + `mbedtls` primitives (`randomBytes`, `randomUUID`, `randomFloat`, `randomInt`, `sha256`, `sha1`, `hmacSha256`, `base64Encode`/`Decode` w/ URL-safe mode, `aesEncrypt`/`Decrypt` AES-GCM, and `totp`), updated `apps/visuals/cube3d.js` with `IMU+MAG` orientation + tare, and added 3 crypto examples (`apps/tools/totp.js`, `apps/tools/cryptobench.js`, `apps/web/jwtdemo.js`).
- **Dynamic Native C Modules & Full Firmware Symbol Exports (`js_native.c`, `native_modules/`):** Added `loadNative()` ELF loader (`espressif/elf_loader`), exported all firmware hardware/OS/QuickJS/math/RTOS C APIs + `CONFIG_ELF_LOADER_ESPIDF_SYMBOLS` / `LIBC_SYMBOLS`, built `lib/{fire,life,mandelbrot,ulab_native,hb_car}.elf`, fixed `IDLE0` `task_wdt` (`CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0=n`), and fixed `apps/main.js` folder-enter `aPress` scope & button release guard.
- **BLE GATT Client & HB-R4304 RC Car Controller (`js_ble.c`, `apps/tools/hb_car.js`, `native_modules/hb_car.c`):** Added NimBLE GATT characteristic discovery, `write`/`read`/`subscribe`/`notifications`, fixed `scan_itvl`/`scan_window` (`rc=530`), and built a smooth IMU-tilt & button RC car controller (`lib/hb_car.elf`) with IMU zeroing and Start/Stop safety toggle.
- **Non-blocking Timers & Background Services (`js_timer.c`, `js_service.c`, `web_ui.h`, `js_transfer.c`):** Added `setTimeout`/`setInterval`/`clearTimeout`/`clearInterval` drained in `app_loop()`, persistent `service` registry + `/storage/services/*.js` auto-start, `/api/services` HTTP management + Web IDE/Settings UI, `apps/tools/services.js`, `apps/tools/timers_demo.js`, `apps/tools/coop_bench.js`, and `services/batt_watch.js`.
- **Directional NeoPixel Wall-Impact Visuals (`lib/led_impact.js`, `apps/visuals/ball.js`, `apps/visuals/balls.js`):** Added reusable directional SK6812 wall-impact & exponential decay module (`createWallImpact`) mapping Left/Right/Top/Bottom collisions onto the Fire's 10 side LEDs (`0..4` right, `5..9` left) with velocity-scaled flash, on-screen LED mirrors, and wall-impact glow.
- **Native IMU + Mag Falling Sand + Water (`js_display.c`, `native_modules/sand.c`, `lib/sand.elf`, `apps/visuals/sand.js`):** Added `display.flushRect(x, y, w, h)` / `js_display_hw_flush_rect(...)` and 32-bit PSRAM copy + double-buffered ping-pong `spi_device_queue_trans` DMA (`36.2 ms` full / `21.7 ms` half), paired with an internal-SRAM full-screen `320x240` (`64x48` grid @ `5x5`, up to `1,250` particles) two-phase Sand + Water + Magnetometer simulator: `Btn A` pours heavy sand (sinks & displaces water upward, darkens when soaked), `Btn C` pours fluid water (levels rapidly, fills air voids underneath sand, seeps into dry sand), `tap B` resets & tares magnet, plus row-band dirty flushes and sand/water-blended side NeoPixels.
- **Native 2D SPH Fluid Simulator (`native_modules/fluid.c`, `lib/fluid.elf`, `apps/visuals/fluid.js`):** Spatial-hashed double-density relaxation SPH (`260..440` particles, fast inverse square root, internal-SRAM `.bss` `34.5 KB`) rendered as a smoothed `80x60` (`4x4` px) free-surface metaball fluid with wave-crest foam highlights across `320x240`, driven by `360°` IMU gravity, BMM150 swirl, row-band dirty `flushRect`, side NeoPixels, and 4 fluid modes (`Water`, `Lava`, `Plasma`, `Mercury`).
- **Hardware Field Tools & Spectrum Analyzer (`js_wifi.c`, `native_modules/spectrum.c`, `apps/hardware/*`):** Added `channel` + `bssid` to `wifi.scanResults()` and `channel` to `wifi.status()`, plus 5 hardware workbench apps: **Audio Spectrum Analyzer** (`lib/spectrum.elf`, `apps/hardware/spectrum.js`: 128-pt Radix-2 FFT @ 8 kHz + Bars / Scope+FFT / Waterfall + NeoPixel VU), **Bubble Level** (`apps/hardware/level.js`: dual vials + 2D bullseye + saved tare), **Compass + Magnet Finder** (`apps/hardware/compass.js`: tilt-compensated BMM150 + figure-8 spin calibration + µT detector), **Wi-Fi Channel & Walk Analyzer** (`apps/hardware/wifimeter.js`: Ch 1–13 congestion curves + target walk meter), and **BLE Proximity Radar** (`apps/hardware/blefinder.js`: live device list + Hot/Cold beacon tracker).
- **Wi-Fi CSI Human / Motion Detector (`js_csi.c`, `native_modules/wifi_human.c`, `apps/hardware/human.js`):** Enabled `CONFIG_ESP_WIFI_CSI_ENABLED=y`, added `csi` JS & native C API (`js_csi_*_raw`: LLTF 52-subcarrier BSSID-locked ring + optional 25 Hz gateway ICMP probe + RMS AGC normalization), and built `lib/wifi_human.elf` (`10.2 KB`) + `apps/hardware/human.js` featuring calibrated empty-room baseline, sensitivity control, subcarrier/motion graph, CSI waterfall heatmap, NeoPixel alert bars, and optional speaker alert chime.

### Pending Roadmap
Tracked in [`SESSION_HANDOFF.md`](SESSION_HANDOFF.md) (Roadmap #4, #7, #8 UX/visuals/DSP and #11–#16, plus `js_audio.c` WAV recorder pacing fix).

