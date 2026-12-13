# ESP32-JSOS (M5Stack Fire QuickJS OS) — Development Manual

> **Living document rule:** Update this manual alongside any code change that adds, modifies, or removes firmware features, JS bindings, launcher/menu UI, partition layout, `sdkconfig` options, or build/flash workflows.

---

## 1. Repository Layout

- `m5stack-quickjs/` — ESP-IDF v5.3 firmware project (`m5stack-quickjs`)
  - `main/` — C firmware, QuickJS engine, hardware drivers, HTTP server, mDNS, REPL
  - `apps/` — JavaScript OS shell (`main.js`) and standalone apps (`.js`), packaged strictly separately from the firmware binary
  - `dist/` — Release artifacts kept in Git (`bootloader.bin`, `partition-table.bin`, `m5stack-quickjs.bin`, `storage.bin`, `ota_data_initial.bin`); **never** store Wi-Fi credentials or secrets in `apps/`, `dist/`, or tracked files
  - `partitions.csv` — 16 MB flash partition table
  - `sdkconfig.defaults` — Persisted IDF configuration (PSRAM, lwIP, IRAM, mbedTLS, BLE)
- `SESSION_HANDOFF.md` — Session-to-session status and historical debugging notes

### Strict Firmware / App Separation
- The firmware binary (`m5stack-quickjs.bin`) contains **no embedded JS apps**.
- `m5stack-quickjs/main/CMakeLists.txt` runs `storage_stage` and `fatfs_create_spiflash_image(storage ...)` on every build:
  - `apps/main.js` -> `/storage/main.js` (boot launcher)
  - All other `apps/*.js` -> `/storage/apps/<name>.js`
- Built output images (`build/m5stack-quickjs.bin`, `build/storage.bin`, etc.) must be copied to `m5stack-quickjs/dist/` before committing release binaries.

---

## 2. Target Hardware (M5Stack Fire)

Verified hardware profile on the target unit:
- **MCU:** ESP32-D0WDQ6 (rev v1.0), 160 MHz CPU
- **Flash:** 16 MB SPI flash (`c8:4018`, `DIO`, 40 MHz)
- **PSRAM:** 4 MB quad PSRAM (`CONFIG_SPIRAM=y`, `CONFIG_SPIRAM_USE_CAPS_ALLOC=y`, bank switching disabled)
- **Display:** ILI9342C / ILI9341 320x240 SPI (`GPIO27`, `GPIO33`, `GPIO32`); built-in 5x7 bitmap font (`scale=1` gives `glyph_w=5`, `glyph_h=7`, `advance=5`)
- **Buttons:** `A = GPIO39`, `B = GPIO38`, `C = GPIO37`
- **NeoPixel Bar:** `GPIO15`, 10 SK6812 LEDs, default wire color order **`GRB`**, RMT TX @ 10 MHz (`T0H=300ns`, `T0L=900ns`, `T1H=900ns`, `T1L=300ns`, reset `280us`), push-pull output
- **I2C Bus:** `SDA=21`, `SCL=22` @ 100 kHz (`0x10`, `0x6C`, `0x75` IP5306 PMIC)

---

## 3. Partition Table (`m5stack-quickjs/partitions.csv`)

| Name | Type / SubType | Offset | Size | Purpose |
| --- | --- | --- | --- | --- |
| `nvs` | `data/nvs` | `0x009000` | `0x6000` (24 KB) | Wi-Fi driver NVS + `"wifi_cfg"` credential fallback |
| `phy_init` | `data/phy` | `0x00f000` | `0x1000` (4 KB) | PHY RF calibration |
| `factory` | `app/factory` | `0x010000` | `3M` | Default firmware binary (`m5stack-quickjs.bin`) |
| `storage` | `data/fat` | `0x310000` | `2M` | FAT+WL filesystem mounted at `/storage` (`storage.bin`) |
| `otadata` | `data/ota` | `0x510000` | `0x2000` (8 KB) | Active OTA slot selector (`ota_data_initial.bin`) |
| `ota_0` | `app/ota_0` | `0x520000` | `2.5M` (`0x280000`) | Web OTA slot 0 |
| `ota_1` | `app/ota_1` | `0x7A0000` | `2.5M` (`0x280000`) | Web OTA slot 1 |

---

## 4. Build Workflow

```bash
cd m5stack-quickjs
source ~/.espressif/python_env/idf5.3_py3.13_env/bin/activate
source ~/esp-idf/export.sh
idf.py build
```

Sync updated images to `dist/` after building:
```bash
cp -f build/m5stack-quickjs.bin dist/m5stack-quickjs.bin
cp -f build/storage.bin dist/storage.bin
```

To inspect `dist/storage.bin` without modifying the repo directory, extract in `/tmp`:
```bash
(cd /tmp && mkdir -p fatfs_chk && cd fatfs_chk && \
  ~/.espressif/python_env/idf5.3_py3.13_env/bin/python \
  ~/esp-idf/components/fatfs/fatfsparse.py --wl-layer enabled \
  /home/neoxharsh/Projects/ESP32-JSOS/m5stack-quickjs/dist/storage.bin)
```

---

## 5. Flashing, Deployment & Hardware Quirks

### 5.1 USB Serial Flashing (Flash-Chip Latch Workaround)
On this unit, running a command that triggers `--after hard_reset` immediately before `write_flash` can latch the SPI flash chip (`flash read err, 1000`). Use a single stub session at `115200` baud:

```bash
cd m5stack-quickjs
source ~/.espressif/python_env/idf5.3_py3.13_env/bin/activate

# Probe ID without resetting out of the stub:
python -m esptool --chip esp32 -p /dev/ttyUSB0 -b 115200 --after no_reset flash_id

# Flash firmware only (0x10000):
python -m esptool --chip esp32 -p /dev/ttyUSB0 -b 115200 --before no_reset --after hard_reset \
  write_flash --verify --flash_mode dio --flash_size 16MB --flash_freq 40m \
  0x10000 dist/m5stack-quickjs.bin

# Or flash all images (bootloader, partition table, firmware, storage, otadata):
python -m esptool --chip esp32 -p /dev/ttyUSB0 -b 115200 --before no_reset --after hard_reset \
  write_flash --verify --flash_mode dio --flash_size 16MB --flash_freq 40m \
  0x1000 dist/bootloader.bin \
  0x8000 dist/partition-table.bin \
  0x10000 dist/m5stack-quickjs.bin \
  0x310000 dist/storage.bin \
  0x510000 dist/ota_data_initial.bin
```

If the board becomes unresponsive right after `Hard resetting via RTS pin...`, unplug USB for 20-30 seconds (no battery connected) and replug.

### 5.2 Fast Wi-Fi Deployment (Apps & OTA)
When the device is reachable at `http://m5fire.local/` (or its STA/AP IP):
- **Upload boot launcher (`apps/main.js` -> `/storage/main.js`):**
  ```bash
  curl -sS --data-binary @m5stack-quickjs/apps/main.js \
    "http://m5fire.local/api/upload?path=&name=main.js"
  curl -sS -X POST "http://m5fire.local/api/reboot"
  ```
- **Upload an app (`apps/<name>.js` -> `/storage/apps/<name>.js`):**
  ```bash
  curl -sS --data-binary @m5stack-quickjs/apps/progress.js \
    "http://m5fire.local/api/upload?path=apps&name=progress.js"
  ```
- **Firmware OTA:** `POST /api/ota` (status via `GET /api/ota/status`). Note: once OTA switches active boot slot in `otadata`, flashing `0x10000` alone will not boot unless `otadata` points back to `factory`.

### 5.3 Wi-Fi Provisioning & NVS Persistence (`js_wifi.c`)
- SoftAP is always active (`APSTA` mode): SSID `M5Stack-QuickJS`, pass `quickjs123`, IP `192.168.4.1`, `WIFI_PS_NONE`.
- STA credentials live in `/storage/wifi.json` (`{"ssid":"...","pass":"...","tz":330}`) and are mirrored into NVS namespace `"wifi_cfg"`.
- If `/storage/wifi.json` is missing (e.g., after flashing a clean `storage.bin`), `js_wifi_load_config()` falls back to NVS `"wifi_cfg"` automatically. Use `POST /api/wifi/forget` (`js_wifi_forget_config()`) to clear both.
- Serial provisioning protocol (`js_transfer.c` `serial_task`): send `PUT <relpath> <len>\n` followed by `<len>` raw bytes on `/dev/ttyUSB0` at `115200` baud (remember `dtr=False, rts=False` when opening the port so you don't reset the chip).

### 5.4 mDNS (`m5fire.local` — `js_mdns.c`)
- Implements an RFC 6762 responder on `224.0.0.251:5353` bound to the STA IP (`IP_MULTICAST_IF`):
  - Standard mDNS queries (`src port == 5353`): responds with `QDCOUNT=0`, `ANCOUNT=1`, full label name `m5fire.local`, `TTL=120`, multicast to `224.0.0.251:5353` (or unicast if `QU` bit `0x8000` is set).
  - Multi-question and compressed-QNAME packets supported (1024-byte receive buffer).
  - Legacy unicast queries (`src port != 5353`): echoes query ID + question with `TTL=10`.
- **Linux host requirement:** `avahi-daemon` must be running for `.local` resolution:
  ```bash
  sudo systemctl enable --now avahi-daemon
  ```

---

## 6. Boot Launcher & Menu (`m5stack-quickjs/apps/main.js`)

- Displays 5 apps per page (`PAGE_SIZE = 5`):
  - **Button A (`0`):** Launch selected app (`m5stack.runApp(name + ".js")`)
  - **Button B (`1`):** Previous app (or **hold B for 1 s** inside any app to return to the menu)
  - **Button C (`2`):** Next app
- **Top bar (`y = 10`):**
  - Left: `M5OS - App Launcher [<page>/<pages>]`
  - Right: `YYYY-MM-DD HH:MM:SS` (`----/--/-- --:--:--` until NTP syncs)
- **Bottom bar (`y = 198` & `y = 220`):**
  - `A:Run  B:Up  C:Down` (`y = 198`)
  - Connection info (`y = 220`):
    - Connected: `IP: <sta_ip> | m5fire.local | AP: 192.168.4.1` (green)
    - Offline: `WiFi: offline | AP: 192.168.4.1` (orange)

---

## 7. Firmware Subsystems & Key JS APIs

### 7.1 Registered QuickJS Globals (`main.c`)
`m5stack`, `console`, `display`, `buttons`, `i2c`, `spi`, `neopixel`, `imu`, `mag`, `audio`, `power`, `time`, `wifi`, `net`, `ble`, `settings`, `temp`, `watchdog`, `fs`, `sd`, `mqtt`.

### 7.2 Notable Module APIs
- **`neopixel` (`js_neopixel.c`):**
  - `setup(gpio, num, brightness?, openDrain?)`, `setPixel(i, r, g, b)`, `fill(r, g, b)`, `clear()`, `show()`, `count()`, `brightness(0..255)`
  - `colorOrder(order?)` — defaults to `"GRB"`; validates permutations of `R,G,B`
  - `progress(pct, r?, g?, b?, bgR?, bgG?, bgB?) -> bool` — lazy-inits the Fire bar (`GPIO15`, `10` LEDs), renders `0..100%` with sub-pixel edge smoothing, and transmits immediately (`apps/progress.js` demonstrates usage)
- **`net` (`js_net.c`):**
  - `get(url, opts?)`, `post(url, body, contentType?, opts?)`, `getJSON(url, opts?)`, `tcping(host, port, timeoutMs?)`
  - HTTPS uses `esp_crt_bundle_attach` (full Mozilla CA bundle in PSRAM via `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y` and `CONFIG_MBEDTLS_HARDWARE_MPI=n`).
  - Response bodies are captured via `http_ev_cb` (`HTTP_EVENT_ON_DATA` / `HTTP_EVENT_REDIRECT`).
- **`wifi` (`js_wifi.c`):**
  - `startScan()`, `scanBusy()`, `scanResults()`, `connect(ssid, pass?)`, `disconnect()`, `status()` (`{ state, ssid, ip, rssi }`), `ip()`, `saveConfig(ssid, pass?, tz?)`, `loadConfig()`
- **`time` (`js_time.c`):**
  - `now()` -> `{ epoch, y, mo, d, h, mi, s, wd }`, `sync(server?, timeoutMs?) -> { ok, epoch, error }`
  - `js_time_auto_sync()` copies `ntpServer` locally and retries up to 4 times with backoff (`0`, `3000`, `8000`, `20000` ms, `6000` ms timeout each) on `IP_EVENT_STA_GOT_IP`.

### 7.3 Web Server (`js_transfer.c`) & TCP REPL (`js_repl.c`)
- **HTTP server** (`httpd_config_t`: `max_open_sockets = 6`, `max_uri_handlers = 28`, `send_wait_timeout = 15`):
  - `GET /` (Web UI), `/api/list`, `/api/download`, `/api/wifi`, `/api/status`, `/api/settings`, `/api/logs`, `/api/sys`, `/api/ota/status`, `/api/firmware/backup`
  - `POST /api/upload`, `/api/delete`, `/api/rename`, `/api/mkdir`, `/api/wifi`, `/api/wifi/forget`, `/api/reboot`, `/api/settings`, `/api/cmd`, `/api/ota`
- **TCP REPL:** port `3333` (dispatched onto main loop via `js_repl_poll()`).

---

## 8. Key `sdkconfig.defaults` Decisions

- `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y` + `CONFIG_SPIRAM_USE_CAPS_ALLOC=y`: keeps Wi-Fi/lwIP buffers in PSRAM so internal SRAM stays ~69 KB free (preventing `httpd_sock_err: 11`, NTP task OOM, and REPL socket failures).
- `CONFIG_LWIP_MAX_SOCKETS=16`, `CONFIG_LWIP_TCP_SND_BUF_DEFAULT=23040`, `CONFIG_LWIP_TCP_WND_DEFAULT=11520`, `CONFIG_LWIP_TCP_RECVMBOX_SIZE=10`.
- `CONFIG_ESP_WIFI_IRAM_OPT=n`, `CONFIG_ESP_WIFI_RX_IRAM_OPT=n`, `CONFIG_COMPILER_OPTIMIZATION_SIZE=y` (`-Os`): prevents `iram0_0_seg` overflow with NimBLE + display + QuickJS.
- `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y`, `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL=y`, `CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN=16384`, `CONFIG_MBEDTLS_SSL_OUT_CONTENT_LEN=4096`, `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`, `CONFIG_MBEDTLS_HARDWARE_MPI=n`.

---

## 9. Changelog & Pending Ported Fixes

### Completed on `main`
- **NeoPixel GRB + `progress()` API:** Fixed default wire color order to `GRB`, added `neopixel.colorOrder()`, `neopixel.progress()`, and `apps/progress.js`.
- **Firmware / Storage Separation & NVS Wi-Fi:** Removed embedded JS apps from firmware (`m5stack-quickjs.bin` + separate FAT+WL `storage.bin` in `dist/`), added NVS `"wifi_cfg"` persistence/fallback and `/api/wifi/forget`.
- **Wi-Fi / Web UI Stability:** Disabled STA/AP modem power-save (`WIFI_PS_NONE`), increased httpd sockets/timeout, routed Wi-Fi/lwIP allocations to PSRAM (`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y`), sized lwIP TCP buffers.
- **HTTPS / TLS Body Capture:** Enabled full Mozilla CA bundle in PSRAM + software MPI and captured HTTP response bodies in `http_ev_cb` (verified with `weather.js`).
- **mDNS (`m5fire.local`):** Updated `js_mdns.c` to emit RFC 6762 compliant responses (`QDCOUNT=0`, multicast to `224.0.0.251:5353` on `IP_MULTICAST_IF`, multi-question + compression support).
- **Launcher UI (`apps/main.js`):** Added `YYYY-MM-DD HH:MM:SS` date/time in top header and bottom IP/AP footer (`IP: <sta_ip> | m5fire.local | AP: 192.168.4.1`).
- **Auto-NTP Reliability (`js_time.c`):** Added local `ntpServer` copy and 4-attempt backoff retry (`0/3/8/20` s, `6` s timeout) on boot/GOT_IP.

### Remaining Items from `SESSION_HANDOFF.md` (`archive/v17n-v18-work`)
1. `m5stack-quickjs/main/js_repl.c` — fix result offset overwrite, `select()` WDT panic after ~5 s connection, bind retry/logging.
2. `m5stack-quickjs/main/js_audio.c` — fix WAV recorder pacing and task stack sizing (`wavrec` reset fix).
