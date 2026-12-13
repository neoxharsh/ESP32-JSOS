# SESSION HANDOFF — M5Stack QuickJS OS (M5OS)

**Date:** Dec 12, 2026 night (session 5 — ROLLBACK to v17; compact below)
**Purpose:** everything a fresh session needs to continue. Permanent docs:
`PROJECT_TRANSFER_FINAL.md` (hardware map, JS API, fix log §4A–4K). This file
= transient state + gotchas + next steps.

---

## 📌 SESSION COMPACT — Dec 12 night (session 5 — rollback to committed v17)

**Read this first. Below the "— HISTORY —" marker: previous sessions' docs
(still-valid reference: §4 hardware truth, §5 gotchas G1–G21).**

### Repo state
- **main = `b9ebd6a`** ("M5OS v17: feature batch") — definitive codebase per
  user decision. **Pushed to GitHub** (origin/main = b9ebd6a; this also
  published c1cc082, which had been unpushed). Working tree clean except
  THIS file (session-5 doc edits left uncommitted on purpose).
- **`archive/v17n-v18-work`** — LOCAL branch, NOT pushed (it contains
  storage_configs/wifi.json = Wi-Fi password). Holds all uncommitted work:
  - **v17c→v17n device fixes**: BRG neopixel order, NTP 4× retry, WAV-recorder
    pacing (board-reset fix), TLS cert bundle (HTTPS weather), menu-clock
    guard, REPL fixes, lwIP TCP_SND_BUF=23040 (blank-page fix), socket bumps.
  - **v18 SPIFFS migration** (abandoned but complete & proven working):
    official ESP-IDF docs workflow (spiffs_create_partition_image →
    spiffsgen.py), flat layout, storage_configs/, tools/make_burner_image.sh,
    simplified storage init (no boot-time erases).
  - tonight's flash-saga forensics (this doc's earlier v18 revision).
- **main does NOT carry the v17c→v17n fixes** — user knows: HTTPS weather,
  correct neopixel colors, wavrec-no-reset etc. are archive-only until
  cherry-picked (user's call, any time).
- v18 artifacts remain on disk (git-ignored): `m5stack-quickjs/dist/
  m5os_fire_burner.bin` (merged burner image, 5.06 MB @ 0x0), build trees.

### Board state
- On-board firmware = **b9ebd6a v17** (boot log: "App version: b9ebd6a") —
  matches main. Boots fine; WiFi connects (**192.168.0.239**, rssi ~-50);
  NTP syncs; mDNS live. User: "lot of other things work in this build."
- **Storage = the sick FAT+WL volume** (session-4 era): directory listing
  works (web file browser shows files) but **file-content reads fail** —
  main.js: `ftell=-1` → "No main.js found" → built-in demo instead of the
  menu; settings.json unparseable → overwritten with defaults; wifi.json
  partially read (tz lost). = WL-state corruption documented in session 4.
  NOT a firmware bug of the committed build.
- **PENDING (user-run command):**
  `esptool --chip esp32 -p /dev/ttyUSB0 -b 921600 erase_region 0x310000 0x200000`
  (IDF env per G8) → firmware self-heals ONCE (format + embedded deploy →
  menu in ~20 s; AP mode, no wifi.json) → push wifi.json via serial PUT
  (pattern: `/tmp/opencode/push_wificonfig.py`) → reboot → LAN.
  User backups: `/tmp/opencode/dev_settings.json`, `dev_record.wav`,
  `wifi_new.json`.

### Session 5 in brief
User wanted M5Burner-style flashing + the official-docs SPIFFS storage
image. Built v18 (SPIFFS per ESP-IDF docs; merged burner image; image
contained all apps + wifi.json + settings.json). Flashed via esptool
(921600 + erase-all + verify — succeeded 3×). It WORKED: image mounted
directly, device on LAN with everything pre-configured. Then within ~10
min: progressive flash-read failures (all-0xFF reads, HTTP endpoints dying,
"Cannot run" apps) and two ROM "flash read err, 1000" boot loops
(Manufacturer 00) — recovered only by full power removal. User, citing that
committed v17 never showed these issues and is "more stable", chose
rollback: main reset to b9ebd6a + pushed; work preserved on the archive
branch. Firmware self-heal/auto-recovery was discussed at length — user is
skeptical of it (wipes data on transient errors; heavy boot-time erase).

### Hardware truth updates (tonight — fold into §4/§5)
- **Flash-chip latching is real and recurring**: ESP32 answers esptool
  (sync/MAC/stub OK) while flash reads fail (Manufacturer 00). Recovery =
  FULL power removal. **USB-unplug alone may NOT be enough on the Fire —
  the battery (IP5306) can keep it powered; a 13 s USB-only cycle left it
  latched, a longer full power-off recovered it.** Power button does
  nothing while USB is connected (official).
- **CP2104 USB bridge drops mid-operation** under load (dmesg: disconnect +
  re-enumerate during an erase) → esptool "Packet content transfer
  stopped"; retry after re-enumeration works.
- **Proven flash pattern**: gate-check `flash_id` first; then
  `write_flash --erase-all --verify --flash_mode dio --flash_freq 40m
  --flash_size 16MB` @ **921600** (1152000 w/o erase-all died mid-write
  once; 921600 + erase-all + verify succeeded 3×).
- Transient all-0xFF storage reads occur right after flash sessions even
  when writes verify clean — check chip state before blaming images.

### Open items (pick up here)
1. Finish board provisioning (erase_region → self-heal → serial-push
   wifi.json → LAN). [pending user command]
2. Cherry-pick decision: v17c→v17n fixes into main or not. [user]
3. Archive branch → push to GitHub? (strip wifi.json first if concerned.)
4. Hardware follow-up (standing): power delivery — cable/battery/source.
   Latches + USB drops + session-4 episodes all point there; chip/board
   replacement is the endgame if latching continues.
5. SPIFFS/burner-image path if revisited: everything on
   `archive/v17n-v18-work` (its SESSION_HANDOFF "v18" section has the
   full build/flash recipes).

### Key locations
- Repo: `~/Projects/ESP32-JSOS` (main = b9ebd6a + archive branch).
- `/tmp/opencode/`: push_wificonfig.py (serial PUT), dev_settings.json,
  dev_record.wav, wifi_new.json, flash logs (flash_v18_spiffs.log,
  flash_final.log, gate_*.log), flash_readback.bin, storage_readback.bin.
- IDF: `~/esp-idf` (v5.3 + LOCAL sta_info cast fix in esp_wpa_main.c —
  re-apply if IDF is ever reinstalled). Build env per gotcha G8.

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