# SESSION HANDOFF & TRANSFER DOC — M5Stack QuickJS OS (ESP32-JSOS)

**Updated:** Dec 13, 2026 (`main`)
**Full API & Setup Reference:** [`DEVELOPMENT_MANUAL.md`](DEVELOPMENT_MANUAL.md)
**Purpose:** Single-source transfer document tracking architecture, verified workflow rules, **Completed Features**, and the **Pending Feature / Library Roadmap** so any new session can resume cleanly without starting from scratch.

---

## 1. Current Hardware & Repo Architecture

- **Board:** M5Stack Fire (`ESP32-D0WD` rev v1.0, 16 MB Flash DIO 40 MHz, 4 MB PSRAM, ILI9342C `320x240` SPI LCD, IP5306 @ `0x75`, IMU SH200Q/MPU6886 @ `0x6C`, BMM150 mag @ `0x10`, 10× SK6812/WS2812B LEDs on GPIO15, SD SPI2 w/ display bus-sharing).
- **Network Access:** LAN Wi-Fi (`m5fire.local` / STA IP via NVS `"wifi_cfg"` fallback + AP `M5Stack-QuickJS` / `quickjs123` @ `192.168.4.1`). HTTP Web IDE on port `80`, TCP REPL on port `3333`.
- **Firmware / App Separation:**
  - `m5stack-quickjs/main/` builds `m5stack-quickjs.bin` (`0x10000` factory / `0x520000` `ota_0` / `0x7a0000` `ota_1`, `0x280000` per OTA slot, ~31% free).
  - `m5stack-quickjs/apps/` (`<dir>/*.js` + `main.js`) + `m5stack-quickjs/lib/` (`/storage/lib/*.js`) build strictly separately into `storage.bin` (`0x310000`, `2 MB` FAT+WL).
  - Prebuilt artifacts live in `m5stack-quickjs/dist/`. **Never** commit `wifi.json`, credentials, or the untracked root `build/` folder.

### Build, Deploy & Verify Workflow
1. **Build:**
   ```bash
   cd m5stack-quickjs && source ~/.espressif/python_env/idf5.3_py3.13_env/bin/activate && source ~/esp-idf/export.sh && idf.py build
   cp build/m5stack-quickjs.bin build/storage.bin dist/
   ```
2. **Validate Web UI JS before build/OTA:** extract `WEB_PAGE[]` from `main/web_ui.h` and run `node --check`.
3. **Wi-Fi OTA (preferred for firmware updates):** `curl -f -X POST --data-binary @m5stack-quickjs/dist/m5stack-quickjs.bin http://m5fire.local/api/ota` (always ask user before flashing/OTA/rebooting).
4. **Storage App/Lib Upload (when updating JS files without USB flash):** use `/api/mkdir` + `/api/upload?path=<dir>&name=<file>` on `http://m5fire.local`.
5. **USB Flash (`115200` baud if flash-chip latch check fails):** see `DEVELOPMENT_MANUAL.md` §4.2.
6. **Workflow Rule:** Work feature-by-feature: create -> test live -> add multiple examples -> verify -> update `DEVELOPMENT_MANUAL.md` & this file -> commit & push (`dist/` included) -> ask user before starting next item.

---

## 2. Roadmap Tracker — Done vs Pending

### Done
- [x] **Core M5OS Hardware & Net Bring-up:** Display ILI9342C SPI (`__builtin_bswap16` RGB565 fix), Input A/B/C, NeoPixel GRB wire order + `neopixel.progress()`, NVS `"wifi_cfg"` + `/api/wifi/forget`, `WIFI_PS_NONE` + PSRAM Wi-Fi/lwIP buffers, full Mozilla TLS CA bundle + HTTPS body capture, RFC 6762 mDNS (`m5fire.local`), auto-NTP 4-attempt retry (`js_time.c`), SPI2-safe microSD navigator (`apps/tools/sd.js`).
- [x] **Image Decoding (`js_image.c`, `js_net.c`):** `display.drawImage()` (`stb_image` JPEG/PNG/BMP/GIF), `net.getBytes()`, `net.download()`, `apps/web/webimg.js`, SD image viewing in `sd.js`.
- [x] **Folder-Driven Launcher & Full-Screen Web IDE (`apps/main.js`, `main.c`, `web_ui.h`, `js_transfer.c`, `js_repl.c`):**
  - Reorganized `apps/` into `/storage/apps/{hardware,media,tools,visuals,web}/`; `main.js` builds folders dynamically via `fs.list()`, `main.c` resolves 1 subfolder deep for bare names, and `main.js` exports `globalThis.m5osRunApp` / `globalThis.m5osBackToMenu`.
  - Fixed httpd upload stack (`8192`) & `%2F` URL decoding; added `POST /api/eval` (`js_repl_eval_sync`), PackBits16 RLE `/api/screen?fmt=rle`, full-viewport collapsible/resizable/shiftable Web IDE with folder tree, autocomplete, syntax highlight, REPL & live logs.
- [x] **Roadmap #1 — ES6 Module Loader (`/storage/lib/` & `/sd/lib/`):** `JS_SetModuleLoaderFunc` in `js_app_loader.c`, `m5stack-quickjs/lib/{math.js,ui.js}`, Web IDE `lib/` workspace view, examples: `apps/visuals/cube3d.js` (`IMU+MAG` orientation + auto-spin), `apps/tools/sysmon.js`, `apps/media/easing_leds.js`.
- [x] **Roadmap #2 — Native `crypto` Module (`js_crypto.c`, `mbedtls` + hardware RNG):** `randomBytes`, `randomUUID`, `randomFloat`, `randomInt`, `sha256`, `sha1`, `hmacSha256`, `base64Encode`/`Decode` (standard + URL-safe), `aesEncrypt`/`Decrypt` (AES-128/192/256-GCM), `totp` (RFC 6238); examples: `apps/tools/cryptobench.js` (7/7 KAT PASS), `apps/tools/totp.js`, `apps/web/jwtdemo.js`.
- [x] **Roadmap #3 — BLE Car Control Implementation (`js_ble.c` GATT Client + `apps/tools/hb_car.js` + `lib/hb_car.elf`):** Added NimBLE GATT characteristic discovery, `write`/`read`/`subscribe`/`notifications`, `scan_itvl`/`scan_window` connect fix (`rc=530`), full firmware native symbol exports in `js_native.c` (`m5stack-quickjs/native_modules/README.md`), and the HB-R4304 RC car controller with native 2-stage smoothed IMU steering, tare/zero, and Start/Stop safety toggle.
- [x] **Roadmap #9 — Timers (`setTimeout` / `setInterval` / `clearTimeout` / `clearInterval`):** Non-blocking C timer queue (`js_timer.c`) drained in `app_loop()` + `apps/tools/timers_demo.js` + native symbol exports.
- [x] **Roadmap #10 — Background Service / Daemon Apps (`/storage/services/` + Service Registry):** Persistent `service` registry (`js_service.c`) surviving foreground app switches, `/storage/services/*.js` boot auto-start (`services/batt_watch.js`), `/api/services` HTTP API, Settings/Web IDE management UI, `apps/tools/services.js` manager, and `apps/tools/coop_bench.js` cooperative performance visualizer.
- [x] **Roadmap #6 — Bouncing Ball with Directional NeoPixel Wall Impact (`lib/led_impact.js`, `apps/visuals/ball.js`, `apps/visuals/balls.js`):** Directional SK6812 wall-impact module mapping Left (`5..9`) / Right (`0..4`) / Top / Bottom bounces onto the Fire's 10 side LEDs with spatial bleed, exponential decay fade, velocity threshold (`MIN_IMPACT_V` for resting IMU balls), on-screen LED mirror strips, and glowing wall flashes.
- [x] **Roadmap #5 — Native IMU + Mag Sand & Water Simulator (`native_modules/sand.c`, `lib/sand.elf`, `apps/visuals/sand.js`):** Internal-SRAM full-screen `320x240` (`64x48` @ `5x5` px, up to `1,250` particles) two-phase simulator where `A` pours heavy rounded sand (displaces water upward & darkens when soaked), `C` pours fluid water (levels rapidly, fills air voids under sand & seeps into dry sand), and `tap B` resets/tares BMM150 iron-filing swirl, with row-band dirty `js_display_hw_flush_rect` + ping-pong SPI DMA and dual-hue side NeoPixels.
- [x] **Native 2D SPH Fluid Simulator (`native_modules/fluid.c`, `lib/fluid.elf`, `apps/visuals/fluid.js`):** Real-time spatial-hashed double-density relaxation SPH (`260..440` particles, `fast_inv_sqrt`) rendered as a smooth `80x60` (`4x4`) metaball surface with wave-crest foam across full `320x240`, driven by `360°` IMU gravity, BMM150 magnetic pull/vortex, side NeoPixels, and 4 modes (`Water`, `Lava`, `Plasma`, `Mercury`).
- [x] **Hardware Workbench Apps (`js_wifi.c`, `native_modules/spectrum.c`, `apps/hardware/{spectrum,level,compass,wifimeter,blefinder}.js`):** Exposed `channel`/`bssid` in `wifi.scanResults()` and `channel` in `wifi.status()`; added native 128-pt FFT Audio Spectrum Analyzer (`lib/spectrum.elf`, Bars/Scope/Waterfall + NeoPixel VU), Dual-Axis Bubble Level w/ saved tare, Tilt-Compensated Compass + Spin Calibration + Magnet Detector, 2.4 GHz Ch 1–13 Wi-Fi Analyzer & Walk Meter, and BLE Beacon Proximity Radar.
- [x] **Wi-Fi CSI Human / Motion Detector (`js_csi.c/.h`, `native_modules/wifi_human.c`, `lib/wifi_human.elf`, `apps/hardware/human.js`):** Enabled `CONFIG_ESP_WIFI_CSI_ENABLED=y` (`sdkconfig`), added `csi` JS & exported native C APIs (`js_csi_start_raw`, `js_csi_stop_raw`, `js_csi_is_active_raw`, `js_csi_count_raw`, `js_csi_pop_amps_raw`), and built AGC-normalized 52-subcarrier motion/presence detector (`Graph` + `CSI Heatmap` views, baseline calibration, sensitivity, NeoPixels, alert chime).

### Pending (Next Items — Ask User Before Starting Each)
- [ ] **Roadmap #4 — Enhanced 3-Button + IMU UX (`lib/gestures.js` + `ui.js` Softkey Bar):** Reusable tap / double-tap / long-hold / auto-repeat / 2-button chord (`A+C`) detector, aligned 3-column bottom softkey labels above buttons A/B/C, hold-to-scrub IMU tilt slider, and IMU shake detector + examples.
- [ ] **Roadmap #7 — Game of Life Performance Optimization (`apps/visuals/life.js`):** Speed up Conway's Game of Life using flat `Uint8Array` double-buffers, only redrawing changed cells (`fillRect` diff), optional fast 32-bit/neighbor-list stepping, and faster frame pacing.
- [ ] **Roadmap #8 — `esp-dsp` (`ulab`-style `dsp` C Module):** `espressif/esp-dsp` `Float32Array` vector ops, matrices, FIR/IIR filters, real/complex FFT (pair with mic spectrum analyzer & IMU+Mag AHRS fusion examples).
- [ ] **Roadmap #11 — QR Code Generator (`qrcodegen`):** Small ~3 KB C QR encoder (`display.drawQR()` or `qr` module) + Wi-Fi Join / URL share examples.
- [ ] **Roadmap #12 — Compression (`tinfl` / `miniz` / `uzlib`):** Inflate/gzip decompression for compressed `.gz` web payloads or SD assets + examples.
- [ ] **Roadmap #13 — WebSockets (`esp_websocket_client` + HTTPD `/ws`):** Real-time client & server WebSockets for Home Assistant / live remote control + examples.
- [ ] **Roadmap #14 — 2D Sprite / Bitmap Blitter & Custom Fonts (`js_display.c`):** PSRAM offscreen sprite sheets, alpha blit, rotated bitmaps, custom fonts for 60 FPS games/dashboards.
- [ ] **Roadmap #15 — Binary Serialization (`protobuf-c` / CBOR):** Compact binary telemetry over MQTT/BLE/HTTP using IDF's built-in `protobuf-c` component.
- [ ] **Roadmap #16 — SQLite (`sqlite3` on `/sd/` microSD):** Offline SQL telemetry/notes storage for PSRAM+SD.
- [ ] **Standing Firmware Fix (`js_audio.c`):** Port WAV recorder pacing and task stack sizing (`wavrec` reset fix) from `archive/v17n-v18-work`.

---

## — HISTORY (sessions 1–4; reference sections §4/§5 remain valid) —

## ⚡ v17 FEATURE BATCH (Dec 12 evening — code complete, build/flash pending)

User-requested batch, ALL code written this session (commit c1cc082 = the
known-good 28-app state; v17 sits on top, uncommitted until device-verified):

| Module | What it does |
|---|---|
| js_watchdog.c | JS loop silent 45 s → auto-reboot (freeze insurance) |
| js_settings.c | /storage/settings.json + JS `settings.*` + web API (bootApp kiosk, autoNtp, ntpServer, volume, ledBrightness, weather*) |
| js_mdns.c | custom mDNS: **m5fire.local** → STA IP (this IDF has NO mdns component) |
| js_ota.c + partitions.csv | **OTA**: otadata@0x510000, ota_0@0x520000, ota_1@0x7A0000 (2.5 MB each). factory+storage KEEP ADDRESSES → existing data survives. POST /api/ota streams+verifies+switches; GET /api/firmware/backup = download running image |
| js_repl.c | **TCP REPL port 3333** (`nc IP 3333`): server task ferries bytes, `js_repl_poll()` in app_loop does the JS_Eval (QuickJS single-threaded); console.log captured into results |
| js_mqtt.c | MQTT (IDF component): event handler queues msgs → JS drains via `mqtt.poll()` in loop |
| js_sd.c | **microSD** (CS=4, SCK=18, MISO=19, MOSI=23 — shares SCK/MOSI with LCD!): bus handover — `sd.mount()` releases LCD bus (display PAUSED, panel holds frame), `sd.unmount()` restores. File ops need mount |
| js_temp.c | ESP32 die temp (`temp.read()` °C, esp_driver_tsens) |
| js_fs.c | `fs.readText/writeText/appendText/exists/remove/size/list/mkdir` (rel → /storage, abs passes through) |
| js_logbuf.c | esp_log hook → 64-line ring → GET /api/logs (web live console) |
| js_net.c REWRITE | esp_http_client backend → **HTTPS works** (weather!), `net.post`, `net.getJSON`; get() shape unchanged. No CA verification (public APIs only) |
| js_audio.c | **WAV recorder** (`audio.recordStart/Stop/recording/recordLevel/recordInfo`; 8-bit PCM mono, adaptive batch pacing) + **playWav** (8/16-bit PCM mono); micRead/micLevel → -1 while recording |
| js_neopixel.c | mutex + `js_np_web_set/off` (web LED control from httpd; lazy-inits bar) |
| js_time.c | NTP core extracted + `js_time_auto_sync()` (GOT_IP hook, settings-gated, 6 h re-sync) |
| js_wifi.c | GOT_IP → mdns update + auto-NTP; DISCONNECTED → mdns offline; `js_wifi_get_ip()` |
| js_display.c | `js_display_bus_release/reinit/is_active` + flush guard (SD handover) |
| js_transfer.c | 11 new endpoints (download/rename/mkdir/logs/settings×2/sys/cmd/ota×2/backup); handlers 16→28 |
| web_ui.h REWRITE | tabs: Files (+download/rename/mkdir) · Config (wifi+settings) · Device (status/sys/LED/tone/reboot) · Logs (tail) · OTA (upload+progress+backup) |
| apps | **rgbtest.js** (color-order diagnostic — user reports bar colors), **weather.js** (Vadodara Open-Meteo + cache), **webshow.js** (random quotes/facts slideshow), **wavrec.js** (recorder UI); **main.js**: live HH:MM:SS menu clock, 32 apps, bootApp kiosk |
| HALL SENSOR | **SKIPPED** — regs exist (RTC_IO_XPD_HALL) but IDF has no readout path; BMM150 mag covers magnets better |

**v17 deploy** (storage survives — wifi.json intact — NO re-bootstrap):
1. `/tmp/opencode/flash_v17.sh` (dynamic chunks + per-chunk retry + full verify)
2. wait ~60 s → device auto-connects (192.168.0.239 or rescan)
3. `/tmp/opencode/deploy_v17.sh [IP]` — verifies v17 endpoints, uploads
   main.js + rgbtest/weather/webshow/wavrec, reboots
4. Test matrix: /api/sys (temp+partition=factory) · /api/ota/status
   (next=ota_0) · http://m5fire.local · REPL · web tabs · rgbtest (USER
   reports colors → fix GRB if needed) · weather (TLS RAM watch!) · wavrec ·
   **OTA end-to-end** (upload same bin → boots ota_0) · sd.mount() w/ card

**Risk watch**: TLS internal-RAM (weather fetch ~50 KB transient — graceful
error if OOM; fallback = shrink CONFIG_MBEDTLS_SSL_MAX_CONTENT_LEN);
first-boot partition migration (factory still boots — otadata blank);
MQTT/tsens/sdspi component additions (binary grows ~150-250 KB).

**Post-flash fixes (Dec 12 evening)**:
- weather.js upload hung the device mid-write (0-byte file left; flaky
  flash chip, G18 pattern) — device self-recovered via reboot; re-upload
  succeeded instantly. webshow/wavrec had actually completed despite curl
  timeouts (verify file SIZES via /api/list, don't trust curl exit codes).
- **mDNS response bugs (fixed, build_v17b)**: (1) send_answer's QNAME scan
  advanced `i++` per byte instead of skipping label data (`i += 1+len`),
  so it read character bytes as length bytes — 'm' (0x6D & 0xC0 = 0x40)
  tripped the compression-pointer check → truncated name. (2) IP was
  byte-reversed: inet_addr() already returns NETWORK order; the >>24/>>16
  shifts double-reversed it on little-endian. Diagnosed by hexdumping the
  wire response + replicating the C algorithm in Python (matched
  byte-for-byte). Fix verified in Python before rebuild: valid 46-byte
  answer, name + IP assertions pass. NOTE: parse_qname was already correct
  (it skips label data properly) — only send_answer's inline scan was buggy.
  **ON-DEVICE VERIFIED (build_v17b): raw query → 46-byte answer,
  id echoed, type=A, ttl=120 → 192.168.0.239. PASS.**
- Laptop note: avahi-daemon is DISABLED on the dev laptop → .local names
  won't resolve HERE; test mDNS with the raw-socket Python query instead
  (send to 224.0.0.251:5353, parse the answer). Phones/Windows resolve it.
- OTA test caveat: /api/firmware/backup streams the FULL 3MB partition
  (esptool-restore image) — too big for the 2.5MB OTA slots; the OTA test
  uploads build/m5stack-quickjs.bin (1.77MB) instead. Backup download is
  verified by size only.

---

## 0. Current device state

- **Firmware**: session-3 build + NTP/TZ fixes flashed (verified running).
  Includes: web file manager + JSON API, `net` module, boot Wi-Fi auto-connect,
  api_list overflow fix, LFN + socket fixes, **NTP seconds-only timestamp
  parse (fixes "random number" syncs)**, **timezone in MINUTES (manual
  gmtime+offset; Kolkata=330)**, displaybench visual showcase.
- **Timezone**: set to **330 min (Asia/Kolkata, UTC+5:30)** via the web API +
  `/api/reboot`; applied at boot from wifi.json. Clock still needs one NTP
  sync (A in netclock/calendar) after each power cycle — no RTC battery.
  Auto-NTP-at-boot is a suggested follow-up.
- **Storage**: partition was wiped and reformatted fresh; all **23 apps +
  main.js (4634 B, 23-app menu) deployed and running**. Verified via
  `/api/list` over the LAN (clean names/sizes).
- **Wi-Fi**: `/storage/wifi.json` = `{"ssid":"TP-Link_AFF0-2.4G","pass":...,
  "tz":0}` — the Fire **auto-connects to the home network at every boot**.
  ⚠ The home router is dual-band with DIFFERENT SSIDs: `TP-Link_AFF0` is
  5GHz (ESP32 cannot use it); `TP-Link_AFF0-2.4G` (ch 8) is the right one.
  Device LAN IP at time of writing: **192.168.0.239** (DHCP — may change).
  File manager: http://192.168.0.239/ (LAN) or http://192.168.4.1/ (AP —
  the AP `M5Stack-QuickJS`/`quickjs123` is ALWAYS on, APSTA mode; use it if
  the LAN IP changes or wifi.json is wrong). Timezone currently UTC (tz:0).
- **Laptop NM state**: home networks autoconnect=yes (restored), the
  M5Stack-QuickJS profile is autoconnect=no (manual bootstrap only).
- **Hardware caveat (standing)**: the flash chip is flaky under write stress
  (hangs → `flash read err` boot loop; recovery = unplug USB → 20 s → replug).
  Safe write paths: chunked esptool writes (§6), `/api/reboot`, power button.
  **Unsafe: pySerial RTS/DTR resets (G13).** A CP2104 USB disconnect was
  observed during an erase spike — battery/cable health remains an open
  question (see §8).

---

## 1. One-paragraph state

Session 3 added: a **web file manager** (browse/upload-files-and-folders/
delete/Wi-Fi-config/status/reboot at http://192.168.4.1/), **boot Wi-Fi
auto-connect** from `/storage/wifi.json` (incl. timezone), a **`net` module**
(HTTP GET + TCP ping over raw lwip sockets), and **8 new apps**:
displaybench (display perf), life, balls (IMU-tilt), fire, fractal (Mandelbrot),
netclock (NTP), httpget, wifiscan — menu now **23 apps / 5 pages**.
Two config fixes were required: `CONFIG_FATFS_LFN_HEAP=y` (storage is FAT with
8.3-only names — `displaybench.js` wouldn't deploy) and
`CONFIG_LWIP_MAX_SOCKETS=8` (4 left the http server no sockets — httpd failed
to start). Also `max_files` 4→8 in the VFS mount. Everything builds green;
deployment to the device was in progress at session end.

---

## 2. Uncommitted changes (git)

Base commit: `5d0be9f` (only commit in repo). Everything is uncommitted:
sessions 1+2 work (9 hardware modules, fixes, 12 apps) **plus** session 3:

**New/changed C (main/):**
- `js_transfer.c` — REWRITTEN: web file manager + JSON API (`/api/list`,
  `/api/upload` (folder-aware), `/api/delete`, `/api/wifi` GET/POST,
  `/api/wifi/forget`, `/api/status`, `/api/reboot`); legacy `/upload` +
  serial PUT kept; AP/STA bring-up moved to js_wifi (`js_wifi_transfer_start`)
- `web_ui.h` — NEW: the file manager HTML/JS page
- `js_wifi.{c,h}` — AP+STA bring-up, event handlers, `wifi.json`
  load/save (cJSON), `js_wifi_boot_connect()` (async boot connect + tz),
  `js_wifi_connect_now()`, `js_wifi_sta_info()`; JS: `saveConfig`/`loadConfig`
- `js_net.{c,h}` — NEW: `net.get(url, timeoutMs?)`, `net.tcping(host, port?)`
- `js_time.{c,h}` — `js_time_set_tz_hours()` export; `time.tz()` now also a
  getter (no args)
- `js_app_loader.c` — VFS `max_files` 4→8
- `main.c` — `js_net_init`, `js_wifi_boot_connect()` after transfer start
- `CMakeLists.txt` — + js_net.c; REQUIRES + `lwip json`
- `sdkconfig` + `sdkconfig.defaults` — `CONFIG_FATFS_LFN_HEAP=y`,
  `CONFIG_LWIP_MAX_SOCKETS=8`
- `js_embedded.h` — regenerated (24 apps)

**New apps (apps/):** `displaybench.js`, `life.js`, `balls.js`, `fire.js`,
`fractal.js`, `netclock.js`, `httpget.js`, `wifiscan.js`
**Changed:** `apps/main.js` (23 apps, 5 pages)

**Helper scripts (/tmp/opencode — may vanish):** `cap_boot.py`,
`put_and_run2.py` (⚠ do NOT use its RTS reset — see G13), `put_robust.py`
(same caveat), `multiapp_padded.js`, `appchunk_*` (app binary chunks for
chunked flashing), build/flash logs.

---

## 3. Config (sdkconfig.defaults) — session-3 additions

- `CONFIG_FATFS_LFN_HEAP=y` — **required**: storage is FAT (esp_vfs_fat +
  wear-levelling); with `LFN_NONE` only 8.3 names work and e.g.
  `displaybench.js` fails with errno 22. Existing 8.3 entries remain readable.
- `CONFIG_LWIP_MAX_SOCKETS=8` — httpd uses 3 sockets internally; with the old
  value (4) `max_open_sockets=3` failed → **httpd wouldn't start**.
- Unchanged from before: `-Os` (mandatory with BT), bank switching OFF
  (IDF v5.3 heap bug — PROJECT_TRANSFER_FINAL.md §8), BT/NimBLE central
  max-conn 1, `ESP_WIFI_IRAM_OPT=n`, `ESP_WIFI_RX_IRAM_OPT=n`,
  `ESP_INT_WDT_TIMEOUT_MS=300`. IRAM ~96% — watch headroom.

---

## 4. Hardware truth (verified on THIS unit)

- **PSRAM 4MB** (2019.7-rev Fire; later units are 8MB). Flash 16MB (GD).
- **I2C** SDA21/SCL22: SH200Q @0x6C (this unit; later revs MPU6886 @0x68),
  BMM150 @0x10, IP5306 @0x75.
- **Speaker** DAC GPIO25. **Mic** ADC GPIO34. **LED bar**: 10× SK6812 GPIO15.
- **Battery**: IP5306 only — 5 coarse steps (reg 0x78[7:4]: 0x0=100/0x8=75/
  0xC=50/0xE=25/else 0), charging (0x70 bit3), full (0x71 bit3). No voltage ADC.
- **Display** ILI9342C: MOSI23 SCLK18 CS14 DC27 RST33 BL32. TF card shares bus.
- Buttons A/B/C = 39/38/37. ⚠ GPIO16/17 = PSRAM — never use.
- ⚠ **Cannot power off while USB connected** (official) — flash-hang recovery
  requires unplugging USB.

---

## 5. Gotchas (read before touching anything)

- **G1 — classic I2C driver is deliberate** (new driver NACKed everything;
  the "old driver" boot warning is expected/harmless).
- **G2 — BMM150**: power bit 0x4B.0 → ID → 0x4C=0x00 (normal, 10Hz) →
  preset reps. Write 0x4B=0x01 directly (glitched RMW could write 0x82 =
  soft reset). Data-ready = 0x48 bit0 (`mag.status().drdy`). Stray magnets
  skew it (speaker magnet nearby) — apps offer tare.
- **G3 — never free the running JS loop function** (setLoop deferred-free).
- **G4 — main.js < 1000 bytes = treated as corrupt → full redeploy.** Test
  scripts uploaded as main.js must be ≥1000 bytes.
- **G5 — serial PUT protocol**: `PUT <name> <size>\n`, wait ≥0.4 s, body,
  expect `OK`. Still supported (legacy).
- **G6 — IRAM ~96%** with BT; `-Os` mandatory.
- **G7 — SH200Q resting offsets** (~1.3g / ~24°/s) — imu app's A-button tare.
- **G8 — build env**: `. ~/.espressif/python_env/idf5.3_py3.13_env/bin/activate
  && . ~/esp-idf/export.sh` (never pipe export.sh into head/tail).
- **G9 — js_embedded.h**: `python3 tools/gen_embedded.py` after editing apps/.
- **G10 — flash-chip hang**: unplug USB → 20 s → replug. `flash_id` = 00:0000
  confirms. Firmware in flash survives.
- **G11 — neopixel**: (a) `show()` returns false when the RMT queue is busy —
  drop the frame, never throw (and the driver now uses `queue_nonblocking`
  so `rmt_transmit` can NEVER block the JS loop). Buffer is internal RAM.
  (b) **`rmt_enable()` after `rmt_new_tx_channel()` is MANDATORY** — see G21.
  (c) Pin driving: **push-pull** (M5Unified normalizes the pad to push-pull;
  the Fire bar is proven working push-pull with the factory firmware). The
  old "open-drain" advice from M5 docs turned out to be a red herring — the
  real bug was the missing rmt_enable (G21). `setup()`'s 4th arg still exists
  for experimentation (default 0 = push-pull).
- **G12 — time.sync() blocks** (≤ timeout) and needs STA connected. Clock
  resets every boot (no RTC) — wifi.json + netclock/calendar handle it.
- **G13 — ⚠ Python serial RTS/DTR "resets" HANG the flash chip.** Observed
  repeatedly (put_and_run2/put_robust). esptool's resets, `/api/reboot`, and
  the power button are safe. Do not script resets through pySerial.
- **G14 — storage is FAT, not LittleFS** (despite old comments). With
  `LFN_HEAP` now enabled, long names work; before that fix, only 8.3 names.
  `format_if_mount_failed` + self-heal nuke exist in js_storage_init.
- **G15 — NetworkManager fights the Fire AP**: the AP has no internet, so NM
  falls back to the home network mid-upload. Before uploading: disable
  autoconnect on home profiles (`nmcli con mod <uuid> connection.autoconnect
  no`), `nmcli con up <M5Stack-QuickJS uuid>`, then restore afterwards.
- **G16 — httpd socket budget**: `LWIP_MAX_SOCKETS=8`, httpd
  `max_open_sockets=3`. Don't lower either without testing the web UI.
- **G17 — firmware updates do NOT replace existing app files.** The loader's
  self-complete deploy only adds *missing* apps; an app that already exists on
  storage keeps its old content even when the new firmware embeds a new
  version (bit us with displaybench/netclock on Dec 12). After any firmware
  build that changes apps/*.js, re-upload the changed files via
  `POST /api/upload?path=apps&name=<file>` (LAN: http://192.168.0.239/) or
  delete them on-device and reboot. Do NOT "fix" this by auto-overwriting on
  every boot — that would clobber user-edited apps.
- **G18 — ⚠ the flash chip is DEGRADING (Dec 12, ongoing).** Pattern: after
  failed/interrupted web uploads (`plasma.js` upload consistently got
  connection-reset; one upload returned ok but the file never appeared), the
  APPS FAT directory came back corrupted (64 garbage entries, size 0) — for
  the SECOND time (first: after the original flash-hang episode). Suspects:
  the chip itself (write stress) and/or the power path (a CP2104 USB
  disconnect was observed during an erase spike). Mitigations in use:
  chunked esptool writes, minimal write counts, prefer firmware-embedded
  deploys over web uploads. **If the FS corrupts again: erase_region
  0x310000 0x200000 + reboot (format + full redeploy) + re-bootstrap
  wifi.json.** Hardware follow-up: battery/cable investigation, then consider
  flash-chip replacement or device replacement.
- **G19 — web upload anomaly (unresolved)**: uploading `plasma.js` (3028 B)
  via the web API consistently failed (RST / 0-byte file) while every other
  file of similar size uploaded fine. Worked around via the firmware-embed
  route. If it recurs, capture the device serial log during the attempt
  (panic? httpd task death?) before blaming the network.
- **G20 — ⚠ chunk count is NOT fixed!** The app binary grows as features are
  added (Dec 12: 1,578,000 B = **7** chunks). A hardcoded "chunks 0-5" loop
  wrote a TRUNCATED image → boot loop with
  `esp_image: Checksum failed` / `Factory app partition is not bootable`
  (note: NO "flash read err" — the chip is fine, the image is incomplete).
  Always: `NCHUNK=$(ls appchunk_* | wc -l)` and loop 0..NCHUNK-1 (§6).
  Recovery for a truncated image: just write the missing tail chunk(s).
  The flash script now ends with `verify_flash 0x10000 <bin>` (full-image
  readback check) so truncation/corruption is caught BEFORE the device boots.
- **G21 — ⚠⚠ `rmt_enable()` is mandatory after `rmt_new_tx_channel()`.**
  Without it, `rmt_transmit()` silently queues transactions that never start
  and returns **ESP_OK** (no error!). Worse: once the trans queue fills
  (depth N), the next `rmt_transmit()` **blocks forever** waiting for a
  completion that never comes. This was the Fire LED bar's "LEDs dark +
  app can't be exited (hold-B dead)" bug — one root cause, two symptoms.
  js_neopixel.c now ports M5Unified's proven LedBus_RMT recipe:
  rmt_enable + 300/900/900/300ns timing + explicit 280µs reset code via a
  bytes+copy encoder + push-pull pad normalization + queue depth 4 +
  `queue_nonblocking=1` in show(). Verified against M5Unified
  LED_Strip_Class.inl (MIT) and the IDF 5.3 rmt_tx.c source.
  **Software-verified Dec 12** via boot self-test (temp main.js driving
  RED→GREEN→BLUE→WHITE at boot): serial shows
  `strip on GPIO15: 10 LED(s), brightness 200, push-pull, rmt enabled` and
  all frames `show -> true` (twice, across two boots). Real menu restored
  (4698 B). **USER CONFIRMED: "Yup, now the RGB works."** — fix closed.

---

## 6. Useful commands

```bash
cd ~/Projects/ESP32-JSOS/m5stack-quickjs
source ~/.espressif/python_env/idf5.3_py3.13_env/bin/activate
source ~/esp-idf/export.sh

idf.py build                          # ~3-4 min

# Chunked flash (the ONLY reliable write path for this flaky chip):
split -b 262144 -d -a 1 build/m5stack-quickjs.bin /tmp/opencode/appchunk_
ESPT="python -m esptool --chip esp32 -p /dev/ttyUSB0 -b 115200"
FLAGS="--flash_mode dio --flash_freq 40m --flash_size 16MB"
$ESPT write_flash $FLAGS 0x8000 build/partition_table/partition-table.bin \
    0x1000 build/bootloader/bootloader.bin
NCHUNK=$(ls /tmp/opencode/appchunk_* | wc -l)     # ⚠ ALWAYS dynamic — see G20
for i in $(seq 0 $((NCHUNK-1))); do
  $ESPT write_flash $FLAGS $(printf '0x%X' $((0x10000 + i*0x40000))) \
      /tmp/opencode/appchunk_$i
done

# Web upload (from this machine; see G15 for the NM dance):
nmcli con mod <home-uuid> connection.autoconnect no
nmcli device wifi connect "M5Stack-QuickJS" password "quickjs123" ifname wlan0
curl -X POST "http://192.168.4.1/api/upload?path=&name=main.js" \
     --data-binary @apps/main.js
curl http://192.168.4.1/api/status
curl -X POST http://192.168.4.1/api/reboot
nmcli con up "TP-Link_AFF0"   # restore home Wi-Fi

# Flash chip health check:
python -m esptool --chip esp32 -p /dev/ttyUSB0 -b 115200 flash_id
```

---

## 7. Verification status

**Hardware-verified (sessions 1-2):** PSRAM boot, I2C scan, IMU/mag setup,
Wi-Fi STA scan, BLE scan, setLoop fix, menu self-heal, 10-LED neopixel drive
sent, DAC tone sent (audibility unconfirmed).

**Pending verification (session 3, deployment in progress):**
- [ ] httpd starts (no "max_open_sockets" error) — check boot log / curl
- [ ] `displaybench.js` deploys (LFN fix) — `/api/list?path=apps` or boot log
- [ ] 23-app `main.js` uploaded + device rebooted into it (size ≥4634)
- [ ] Web file manager UI works in a browser (list/upload/delete/wifi/reboot)
- [ ] wifi.json boot auto-connect (set via web UI, reboot, check `/api/status`)
- [ ] netclock NTP sync (needs STA connected)
- [ ] httpget fetch (device's own AP: `http://192.168.4.1/`)
- [ ] New sims render: life, balls (tilt!), fire, fractal
- [ ] displaybench numbers (FB fill MB/s, flush fps, ...)
- [ ] Speaker audibility (never confirmed by the user)

---

## 8. Suggested follow-ups

- **Commit the work** (everything uncommitted — §2). Three sessions of work.
- Hardware: battery/cable investigation for the flash-hang root cause (§0).
- BLE GATT (service discovery/read/write/notify) — scan+connect only now.
- `audio`: WAV streaming from /storage.
- `setTimeout`/`setInterval` via `JS_ExecutePendingJob` in `app_loop`.
- Calendar/netclock: persist last-set time in NVS (survive reboot w/o Wi-Fi).
- Mag: rotate-to-calibrate hard/soft-iron helper.
- Web UI: file download (read endpoints exist in spirit; /api/download missing).


---

## Dec 14 2026 — Dynamic Native ELF Modules (`loadNative`)

* Added `espressif/elf_loader` (`main/js_native.c`, `main/js_native.h`) with `CONFIG_ELF_DYNAMIC_LOAD_SHARED_OBJECT=y` and `CONFIG_ELF_LOADER_LOAD_PSRAM=y` (plus `CONFIG_FREERTOS_PLACE_FUNCTIONS_INTO_FLASH=y` and `CONFIG_RINGBUF_PLACE_FUNCTIONS_INTO_FLASH=y` for IRAM headroom).
* Built & uploaded native `.elf` modules to `/storage/`: `fire.elf`, `mandelbrot.elf`, `life.elf`, `ulab_native.elf`.
* Updated `apps/visuals/fire.js`, `apps/visuals/fractal.js`, and `apps/visuals/life.js` to use `loadNative(...)`.
* Fixed `apps/main.js` folder-enter bounce (`waitARelease`) so pressing `A` to open a folder no longer immediately launches the first app.


---

## Dec 14 2026 — Dynamic Native ELF Modules (`loadNative`)

* Added `espressif/elf_loader` (`main/js_native.c`, `main/js_native.h`) with `CONFIG_ELF_DYNAMIC_LOAD_SHARED_OBJECT=y` and `CONFIG_ELF_LOADER_LOAD_PSRAM=y` (plus `CONFIG_FREERTOS_PLACE_FUNCTIONS_INTO_FLASH=y` and `CONFIG_RINGBUF_PLACE_FUNCTIONS_INTO_FLASH=y` for IRAM headroom).
* Built & uploaded native `.elf` modules to `/storage/`: `fire.elf`, `mandelbrot.elf`, `life.elf`, `ulab_native.elf`.
* Updated `apps/visuals/fire.js`, `apps/visuals/fractal.js`, and `apps/visuals/life.js` to use `loadNative(...)`.
* Fixed `apps/main.js` folder-enter bounce (`waitARelease`) so pressing `A` to open a folder no longer immediately launches the first app.
