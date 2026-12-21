# JavaScript App Development Guide (`ESP32-JSOS`)

## 1. App Structure & Lifecycle

Apps live under `/storage/apps/<category>/<name>.js` (e.g. `hardware/`, `media/`, `tools/`, `visuals/`, `web/`, or your own folder). Any `.js` added to `/storage/apps/<folder>/` appears automatically in the M5OS launcher.

- **Main loop:** Register your frame function via `m5stack.setLoop(fn)` (called every ~16 ms; beats the 45 s freeze watchdog automatically).
- **Isolated ES module scope:** Apps run as ES6 modules (`JS_EVAL_TYPE_MODULE`). Global launcher hooks `m5osRunApp("dir/app.js")` and `m5osBackToMenu()` are exported on `globalThis` for IDE/REPL hot-reloading.
- **Returning to Menu (`hold B >= 1000 ms`):** `apps/main.js` exits back to the menu when Button `B` (`1`) is held for 1 second. If your app plays audio, runs a BLE scan, or lights NeoPixels, stop them when `B` is held for `>= 850 ms` before exiting:

```javascript
var bDownAt = -1;
function cleanup() {
    try { ble.stopScan(); } catch (e) {}
    try { audio.stop(); } catch (e) {}
    try { neopixel.off(); } catch (e) {}
}

m5stack.setLoop(function () {
    var now = m5stack.millis();
    if (buttons.isPressed(1)) {
        if (bDownAt < 0) bDownAt = now;
        else if (now - bDownAt >= 850) cleanup();
    } else if (bDownAt >= 0) {
        if (now - bDownAt < 600) {
            // Handle short B tap safely without firing on long-hold exit!
        }
        bDownAt = -1;
    }
    // ... draw & display.flush() ...
});
```

---

## 2. ES6 Modules (`/storage/lib/` & `/sd/lib/`)

Standard `import` / `export` works across modules:
- Bare (`import { clamp } from "math.js"` or `"math"`) and `"lib/..."` resolve in `/storage/lib/` (then `/sd/lib/`).
- Relative (`"./helper.js"`, `"../lib/foo.js"`) resolves from the importing file.
- Absolute (`"/storage/..."`, `"/sd/..."`) resolves directly on VFS.

Built-in libraries bundled in `app_sdk/lib/`:
- **`math.js`**: `clamp`, `lerp`, `mapRange`, `deg2rad`, `rad2deg`, `vec3`, `add3`, `sub3`, `dot3`, `cross3`, `norm3`, `rotX`, `rotY`, `rotZ`, `project3D`, `stats(arr)`, `easeInOutQuad`
- **`ui.js`**: `rgb565(r,g,b)`, `drawHeader(title, right?, bg?, fg?)`, `drawFooter(hint, bg?, fg?)`, `drawBar(x,y,w,h,pct,fg?,bg?,border?)`, `drawSparkline(x,y,w,h,arr,color?,minV?,maxV?)`
- **`led_impact.js`**: `createWallImpact(opts)` for directional 10-LED SK6812 wall bounce physics.

---

## 3. Built-in JavaScript APIs

### `m5stack`, `console`, Timers & Services
| API | Description |
| --- | --- |
| `m5stack.millis()` | Milliseconds since boot (`int32`). |
| `m5stack.setLoop(fn)` | Register frame loop callback (~16 ms target). |
| `m5stack.gc()` | Force QuickJS garbage collection. |
| `m5stack.runApp(name)` | Load & run `/storage/apps/<name>.js`. |
| `m5stack.memInfo()` | `{ psramTotal, psramHeapTotal, psramHeapFree, psramHeapMinFree, internalTotal, internalFree }`. |
| `loadNative(path)` | Load compiled native `.elf` module (`"/storage/lib/mod.elf"` or `"lib/mod.elf"`). |
| `setTimeout(fn, ms)` / `setInterval(fn, ms)` | Non-blocking JS timers (`clearTimeout(id)` / `clearInterval(id)`). |
| `service.register(name, intervalMs, fn)` | Register background daemon service; `start`, `stop`, `enable`, `disable`, `list`, `running`. |
| `watchdog.beat()` / `watchdog.status()` | Kick 45 s freeze watchdog / inspect `{ beats, silentMs, timeoutMs }`. |
| `console.log(...args)` | Write to serial/buffered log ring & TCP REPL. |

### `display` (`320 × 240`, 16-bit RGB565)
Constants: `display.width` (`320`), `display.height` (`240`), `display.BLACK` (`0x0000`), `display.WHITE` (`0xFFFF`), `display.RED` (`0xF800`), `display.GREEN` (`0x07E0`), `display.BLUE` (`0x001F`), `display.YELLOW` (`0xFFE0`), `display.CYAN` (`0x07FF`).

| Method | Description |
| --- | --- |
| `display.clear([color])` | Fill PSRAM framebuffer (`0x0000` default). |
| `display.fillRect(x, y, w, h, col)` | Filled rectangle (`fillRectangle` alias). |
| `display.fillCircle(cx, cy, r, col)` | Filled circle. |
| `display.drawCircle(cx, cy, r, col)` | Circle outline. |
| `display.drawLine(x0, y0, x1, y1, col)` | Bresenham line. |
| `display.setPixel(x, y, col)` | Single pixel. |
| `display.setTextSize(scale)` | 5x7 font multiplier (`1..8`). |
| `display.setText(x, y, text, col)` | Draw ASCII text (`\n` advances line). |
| `display.drawImage(src, x?, y?, maxW?, maxH?, fit?)` | Decode JPEG/PNG/BMP/GIF (`src` = file path, `ArrayBuffer`, or `Uint8Array`). |
| `display.flush()` | Full-screen ping-pong SPI DMA transfer (~36 ms). |
| `display.flushRect(x, y, w, h)` | Fast partial sub-rectangle SPI DMA transfer (ideal for high FPS UI/games). |

### `buttons`
Keys (`buttons.keys`): `KEY_A` (`0`), `KEY_B` (`1`), `KEY_C` (`2`).
- `buttons.isPressed(key)` — live held state
- `buttons.wasPressed(key)` / `buttons.wasReleased(key)` — edge-triggered (avoid calling both `wasPressed` and `wasReleased` on the same key in one frame)
- `buttons.readAll()` — `[aBool, bBool, cBool]`

### `neopixel` (SK6812 Side Bars, GPIO 15, 10 LEDs)
Fire physical LED index layout: **Right bar (`0..4` top→bottom or bottom→top per bezel: check `0..4` right, `9..5` left)**.
- `neopixel.setup(gpio=15, count=10, brightness=255, openDrain=0)`
- `neopixel.setPixel(i, r, g, b)` / `neopixel.fill(r, g, b)` / `neopixel.clear()` / `neopixel.off()`
- `neopixel.show()` — non-blocking RMT transmit (`bool`)
- `neopixel.brightness(0..255)` / `neopixel.colorOrder("GRB")` / `neopixel.progress(pct, r, g, b, bgR, bgG, bgB)`

### `audio` (DAC1 Speaker GPIO25 + Analog Mic GPIO34)
- `audio.setup(rateHz=22050)` / `audio.volume(0..255)`
- `audio.tone(freqHz, ms?)` / `audio.stop()` / `audio.playing()`
- `audio.micRead()` (single 12-bit sample `0..4095`) / `audio.micLevel()` (peak-to-peak over 16 samples)
- `audio.recordStart(file?, rateHz?, maxSec?, shift?)` / `audio.recordStop()` / `audio.recording()` / `audio.recordLevel()` / `audio.recordInfo()` / `audio.playWav(file)`

### `imu` (`SH200Q @0x6C` / `MPU6886`) & `mag` (`BMM150 @0x10`)
- `imu.setup(addr?)` → `bool`; `imu.read()` → `{ ax, ay, az, gx, gy, gz, temp }` (`±8g`, `±2000 dps`, `°C`); `imu.whoami()`
  - Screen gravity convention on M5Fire: `grav_x = -ax`, `grav_y = ay` (so a floating spirit bubble moves toward `+ax`, `-ay`).
- `mag.setup(addr?)` → `bool` (wait `>= 250 ms` for first 10 Hz conversion before latching baseline); `mag.read()` → `{ x, y, z }` (~`0.3 µT/LSB`); `mag.whoami()` (`0x32`); `mag.status()`

### `power`, `i2c`, `spi`
- `power.status()` → `{ ok, level, charging, full, raw0, raw1, raw2, rawLevel }`; `power.level()`; `power.isCharging()`; `power.isFull()`
- `i2c.setup(sda=21, scl=22, freqHz=100000)` / `i2c.scan()` / `i2c.read8(addr, reg)` / `i2c.write8` / `i2c.read16` / `i2c.write16` / `i2c.readBytes(addr, reg, len)` / `i2c.writeBytes(addr, reg, arr)`
- `spi.setup({ mosi, miso?, sclk, cs, hz?, mode?, host? })` / `spi.transfer(txArr, rxLen?)` / `spi.write(txArr)` / `spi.close()`

### `wifi`, `net`, `mqtt`, `ble`, `time`
- `wifi.startScan()` / `wifi.scanBusy()` / `wifi.scanResults()` → `[{ ssid, rssi, auth, channel, bssid }]`
- `wifi.connect(ssid, pass?)` / `wifi.disconnect()` / `wifi.status()` → `{ state, ssid, ip, rssi, channel }` / `wifi.ip()` / `wifi.saveConfig(ssid, pass?, tz?)` / `wifi.loadConfig()`
- `csi.start(probeHz?)` / `csi.stop()` / `csi.active()` / `csi.stats()` → `{ active, count, rateHz, rssi, channel, hasTargetMac }` / `csi.readAmps()` → `[52 floats]` | `null`
- `net.get(url, ms?)` / `net.getJSON(url, ms?)` / `net.getBytes(url, ms?, maxBytes?)` / `net.download(url, path, ms?, max?)` / `net.post(url, body, type?, ms?)` / `net.tcping(host, port?, ms?)`
- `mqtt.setup(broker, port?, clientId?, user?, pass?)` / `status()` / `subscribe(topic, qos?)` / `unsubscribe(topic)` / `publish(topic, payload, retain?)` / `poll()` / `stop()`
- `ble.init()` / `ble.ready()` / `ble.startScan(ms?)` / `ble.scanBusy()` / `ble.stopScan()` / `ble.scanResults()` → `[{ address, addrType, rssi, name }]` / `ble.connect(addr, type?)` / `ble.disconnect()` / `ble.status()` / `ble.characteristics()` / `ble.write(uuid, data, noResp?)` / `ble.read(uuid)` / `ble.readResult()` / `ble.subscribe(uuid)` / `ble.notifications()`
- `time.now()` → `{ epoch, y, mo, d, h, mi, s, wd }` / `time.epoch()` / `time.set(...)` / `time.tz(mins?)` / `time.sync(server?, ms?)`

### `fs`, `sd`, `settings`, `crypto`
- `fs` (`/storage/`): `readText(path)`, `writeText(path, str)`, `appendText(path, str)`, `exists(path)`, `remove(path)`, `size(path)`, `list(dir?)`, `mkdir(path)`
- `sd` (`/sd/`): `mount()`, `unmount()`, `mounted()`, `info()`, `readText`, `writeText`, `exists`, `remove`, `list`, `mkdir`
- `settings`: `get(key)`, `set(key, val)`, `all()`, `save()`
- `crypto`: `randomBytes(len)`, `randomUUID()`, `randomFloat([min,]max)`, `randomInt([min,]max)`, `sha256(d, fmt?)`, `sha1(d, fmt?)`, `hmacSha256(k, d, fmt?)`, `base64Encode(d, urlSafe?)`, `base64Decode(s, asText?)`, `aesEncrypt(k, iv, pt)`, `aesDecrypt(k, iv, buf, asText?)`, `totp(b32, epoch?, digits?, step?)`

---

## 4. Deployment & Debugging Endpoints

- **Upload:** `POST http://m5fire.local/api/upload?path=apps/tools&name=my_app.js` (raw body; pass `-H "Expect:"` in `curl`)
- **Hot-run:** `POST http://m5fire.local/api/eval` body `m5osRunApp("tools/my_app.js")` (return to menu: `m5osBackToMenu()`)
- **Logs:** `GET http://m5fire.local/api/logs`
- **System Info:** `GET http://m5fire.local/api/sys`
- **Reboot:** `POST http://m5fire.local/api/reboot`
- **TCP REPL:** Connect to `m5fire.local:3333` with `nc` / PuTTY for interactive JS evaluation.
