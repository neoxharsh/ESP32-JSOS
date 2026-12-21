# Project Transfer: M5Stack Fire Scriptable OS (M5OS) — updated Dec 12 2026 (final-firmware port)

> This document supersedes the earlier transfer notes (the scaffold it planned is now
> built, flashed, and running on the device). Read this fully before changing anything.

## 1. ⚠️ PROJECT MAP — read first (source of past confusion)

There are **three separate copies** of this idea on disk:

| Path | Status | Role |
|---|---|---|
| `~/Projects/ESP32-JSOS/m5stack-quickjs/` | **FINAL PROJECT — flashed on the device as of Dec 12 2026** | The real M5Stack-QuickJS firmware (Wi-Fi AP `M5Stack-QuickJS` / `quickjs123` @ http://192.168.4.1, FAT storage, HTTP app upload, app loader). Development continues here. |
| `~/Projects/m5stack-quickjs/` | OLD SNAPSHOT (Dec 11 ~13:00) of the same firmware | Superseded: the ESP32-JSOS copy has newer main.c / js_display.c / apps. Keep only as read-only reference. |
| `~/Projects/ESP32-OS/m5stack_display/` | PROVEN DRIVER SCAFFOLD ("working copy") | Standalone menu OS `m5stack_fire_os`. Its `components/display/ili9342c.c` is the hardware-proven display driver that was ported into the final project (see §6 entry 9). |

Only one firmware lives on the device at a time. The device now boots the FINAL
firmware, built from `~/Projects/ESP32-JSOS/m5stack-quickjs`:

```bash
cd ~/Projects/ESP32-JSOS/m5stack-quickjs
. ~/esp-idf/export.sh
idf.py -p /dev/ttyUSB0 build flash
```

To flash the scaffold's menu OS instead: `cd ~/Projects/ESP32-OS/m5stack_display &&
. ~/esp-idf/export.sh && idf.py -p /dev/ttyUSB0 flash`. If a build misbehaves after
moving/copying a project, `idf.py fullclean build` (stale build dirs from other
paths have bitten before).

## 2. Hardware (M5Stack Fire)

* ESP32-D0WDQ6 rev1, dual-core; **4 MB PSRAM mapped** (log says "Found 4MB PSRAM device";
  marketing 8 MB is only reachable with bankswitching — not enabled), 16 MB flash (GD).
* ILI9341-compatible panel 320x240 landscape, SPI2_HOST @ 40 MHz **half-duplex**.
* **Proven pin map** (matches m5stack-quickjs `main/js_display.c`):
  MOSI=GPIO23, SCLK=GPIO18, MISO=unused, CS=GPIO14, DC=GPIO27, RST=GPIO33, **Backlight=GPIO32**.
  (GPIO19 is the SD/MISO line — the original scaffold wrongly used it as MOSI.)
* Buttons (active-low, internal pull-ups): **A=GPIO39, B=GPIO38, C=GPIO37**.
* ILI9341 init sequence proven on this panel is embedded in
  `components/display/ili9342c.c` (`init_display()`) — copied from the reference.

## 3. Toolchain & device workflow

* ESP-IDF **v5.3** at `~/esp-idf` (Python env `~/.espressif/python_env/idf5.3_py3.13_env`).
* ⚠️ System `python3` is now 3.15 (brew) and IDF 5.3 rejects it — `export.sh` fails with
  "Cannot import module esp_idf_monitor" unless you activate the py3.13 venv first:
  `. ~/.espressif/python_env/idf5.3_py3.13_env/bin/activate` before `. ~/esp-idf/export.sh`.
* Device: `/dev/ttyUSB0`, user in `dialout`. Serial console 115200 (USB-UART bridge).
* Build+flash from the project dir:

```bash
cd ~/Projects/ESP32-OS/m5stack_display
. ~/esp-idf/export.sh
idf.py -p /dev/ttyUSB0 build flash
```

* Background (non-interactive) runs that work (plain nohup does not):

```bash
setsid bash -c '. /home/neoxharsh/esp-idf/export.sh >/dev/null 2>&1; \
  exec idf.py -p /dev/ttyUSB0 build flash' > /tmp/log 2>&1 < /dev/null &
```

* Serial readback snippet:

```bash
~/.espressif/python_env/idf5.3_py3.13_env/bin/python - <<'EOF'
import serial, time
s = serial.Serial('/dev/ttyUSB0', 115200, timeout=1)
s.setDTR(False); s.setRTS(False)
s.setRTS(True); time.sleep(0.1); s.setRTS(False)   # capture boot from reset
end = time.time() + 10; buf = b''
while time.time() < end: buf += s.read(4096)
print(buf.decode('utf-8', 'replace'))
EOF
```

* If a build misbehaves after moving/copying the project, `idf.py fullclean build`
  (stale build dirs from other paths have bitten before).

## 4. Current on-device behavior (verified Dec 11 2026)

Boot log chain (all OK): PSRAM init → `m5os: === M5Stack Fire Scriptable OS ===` →
display init OK (320x240) → LittleFS mounted at `/fs` → `File: menu.js` listed →
`QuickJS engine initialized with native bindings` → `Loading app: /fs/apps/menu.js` →
JS `print("Loading menu...")` on serial → menu.js runs a **blocking** button-poll loop
(`while (currentApp < 0) { handleButtons(); delay(50); }`). Screen shows the M5OS menu
("M5OS Menu / Scriptable OS", 3 items, "A: Select B: Prev C: Next").


### 4b. On-device behavior — FINAL firmware (verified Dec 12 2026)

`~/Projects/ESP32-JSOS/m5stack-quickjs` boots: NVS -> FAT storage mounted at
`/storage` (2MB `storage` data/fat partition, format-if-mount-failed) -> Wi-Fi AP
`M5Stack-QuickJS` / `quickjs123` (web console at http://192.168.4.1) -> display init
(direct SPI, proven config) -> buttons -> QuickJS -> runs `/storage/main.js` if
present, else the built-in bouncing-ball demo. JS API: `display.{clear, fillRect,
fillRectangle, fillCircle, setPixel, drawLine, drawCircle, setText, flush, width,
height, BLACK..CYAN color constants}`, `buttons.{isPressed, wasPressed,
wasReleased, readAll, keys}`, `m5stack.{millis, setLoop, gc}`, `console.log`.
Apps are installed over Wi-Fi (upload to /storage/main.js) or with
`tools/upload_folder.py`.

## 5. Architecture of `m5stack_display`

```
CMakeLists.txt               EXTRA_COMPONENT_DIRS: display, fs, js_bindings (quickjs_src autodetected)
sdkconfig.defaults           16MB flash, PSRAM(CAPS_ALLOC, quad 40MHz), custom table, 240MHz, 16k main stack
partitions.csv               nvs 0x9000 | phy 0xf000 | factory app 0x10000 (4MB) | storage littlefs 0x410000 (0xBF0000)
main/main.c                  app_main: display_init → fs_init → js_init → run_app("/fs/apps/menu.js")
main/idf_component.yml       depends: joltwallet/littlefs ^1.14 (fetches as joltwallet__littlefs 1.23.4)
main/CMakeLists.txt          littlefs_create_partition_image(storage ../fs_root FLASH_IN_PROJECT)
fs_root/apps/menu.js         THE COPY THAT GETS FLASHED into the storage partition (image root = /fs)
components/quickjs_src/      vendored quickjs-ng (header-only cutils.h; lib = quickjs.c libregexp.c libunicode.c dtoa.c)
components/display/ili9342c.c  rewritten this session (proven pins/init/font, see §6)
components/fs/littlefs_fs.c  esp_vfs_littlefs_register(NULL label → first littlefs partition), mount /fs
components/js_bindings/native_api.c  QuickJS runtime + JS globals (below)
apps/menu.js                 source-of-truth menu app (copy lives in fs_root/apps/ — keep in sync!)
```

JS globals registered by `js_init()`: `print, log, fillScreen, fillRect, setPixel,
drawCircle, fillCircle, drawLine, drawHLine, drawVLine, setText, getButtons, millis,
delay, setTimeout, setInterval, clearTimeout, clearInterval, readFile, DISPLAY_WIDTH,
DISPLAY_HEIGHT, BLACK, WHITE, RED, GREEN, BLUE`.

JS heap = PSRAM via custom `JSMallocFunctions` in native_api.c (heap_caps SPIRAM first,
internal fallback). Serial `print()` goes to UART0 @115200.

## 6. Session log — every fix applied (do not undo)

1. **quickjs_src build**: dropped nonexistent `cutils.c` from SRCS (this ng version is
   header-only — verified against its meson.build); `REQUIRES heap` (not esp_heap_caps);
   `-Wno-error` + warning suppression for vendored code (IDF `-Werror=format=` killed it).
2. **native_api.c**: `JSValueFunc`→`JSValue`; `JSMallocFunctions` fields are
   `js_calloc/js_malloc/js_free/js_realloc/js_malloc_usable_size` (usable_size via
   `heap_caps_get_allocated_size`); replaced nonexistent `JS_ToUint16` with
   `js_to_color()` helper; buttons 39/38/37; added stdlib.h.
3. **Entropy**: quickjs-ng's default RNG opens `/dev/urandom` → runtime creation failed
   on ESP32. Fix: `js_random_bytes_cb()` (esp_fill_random) passed via `JS_NewRuntime3()`.
   This was the silent "Failed to create JS runtime" bug.
4. **littlefs_fs.c**: conf struct has no `max_files`; field is `read_only` (removed both,
   defaults fine); added `<dirent.h>`, `<sys/stat.h>`; label NULL = first littlefs partition.
5. **display/ili9342c.c REWRITTEN** from the proven reference (m5stack-quickjs
   `main/js_display.c`): correct pins, SPI2_HOST 40MHz **SPI_DEVICE_HALFDUPLEX**
   (full-duplex caps at 26.7MHz → spi_bus_add_device failed), proven ILI9341 init table,
   CASET 0x2A / PASET 0x2B / RAMWR 0x2C windowing, real DMA buffer for fills (NULL
   tx_buffer makes the SPI master SKIP the MOSI phase — original fills drew nothing),
   5×7 font ported from reference. **Font data is COLUMN-major** (font[glyph][col] =
   7 row bits, bit0 = top row) — the renderer inherited from the reference
   (js_display.c) read it transposed and produced garbled glyphs; fixed here to
   iterate columns-as-bytes/rows-as-bits. 2× text scale (see TODO #1).
6. **main.c**: app path `/fs/apps/menu.js` (was `/apps/menu.js`, FS mounts at `/fs`);
   includes flattened (`ili9342c.h`, `littlefs_fs.h`, `native_api.h`).
7. **CMake REQUIRES**: display/js_bindings += esp_driver_gpio; js_bindings += esp_hw_support.
8. **packaging**: `littlefs_create_partition_image(storage ../fs_root FLASH_IN_PROJECT)`
   so `idf.py flash` writes menu.js at 0x410000 (storage.bin ~12.5MB, mostly blank).

9. **Display port into the FINAL firmware (Dec 12)**: `~/Projects/ESP32-JSOS/
   m5stack-quickjs/main/js_display.c` was still the "panel probe" diagnostic
   (FW_DISPLAY_VER 5 — blinked the backlight 5x, then looped FOREVER cycling
   ILI9342C/ILI9342E x SPI mode 0/3 with red/cyan screens; because the probe
   loop never returned from js_display_hw_init(), QuickJS NEVER booted in the
   evening builds). Replaced with the proven direct-SPI driver ported from the
   working copy (ili9342c.c): half-duplex 40MHz mode 0, proven init table,
   PSRAM framebuffer + internal-RAM DMA bounce buffer (20-line chunks) for
   flush, fixed COLUMN-major 5x7 font at 2x. JS API preserved and extended
   (added setPixel/drawLine/drawCircle/setText + color constants). Probe
   backup kept at `main/js_display.c.probe-diag-v5.bak`.

## 7. TODO / known issues (priority order)

1. **Text readability** — glyphs were garbled (transposed renderer, fixed in §6.5);
   now correct at 2× (10px wide, 11px advance, 14px tall). If still poor: (a) scale 3× for titles via a size param
   in `display_set_text`, (b) generate a real 8×12 font (Pillow render of a monospace TTF
   into `uint8_t[95][12]`, fix the old `uint8_t idx` overflow bug — must be `int`), or
   (c) adopt the reference's framebuffer approach (`js_display.c` keeps a full RGB565
   framebuffer in PSRAM and flushes with esp_lcd — smoother, no SPI per-primitive cost).
2. **menu.js sub-apps missing**: `ball.js` / `wave.js` / `triangle.js` don't exist
   (`readFile` → null → eval skipped → "App finished" screen). Write them into
   `fs_root/apps/` and reflash, or add a runtime file-upload path (Wi-Fi + HTTP like the
   reference firmware, or serial upload).
3. **Timers never fire**: `main.c` never calls `js_event_loop()` (and app_main blocks in
   menu.js's own loop anyway). Needed before any app relies on setInterval/setTimeout.
4. **Duplicate menu.js**: `apps/menu.js` (source) vs `fs_root/apps/menu.js` (flashed).
   Keep in sync or build the image from a staging pipeline.
5. **PSRAM**: 4MB mapped. To use the Fire's full 8MB: CONFIG_SPIRAM_BANKSWITCH_ENABLE.
6. **main.c banner lies**: prints "240MHz, 8MB PSRAM" statically (240 is now true via
   CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240; 8MB isn't).
7. `components/quickjs_src` still contains full upstream tree (tests/docs/git) — ~fine,
   but could be slimmed.
8. Watch for the stale-build/duplicate-copy trap (§1) when switching projects.

## 8. Quick recipes

* Add an app: edit `fs_root/apps/*.js` → `idf.py -p /dev/ttyUSB0 flash` (storage image is
  flashed every time; ~45s of the flash time).
* JS API smoke test: `print`, `fillRect(0,0,320,240,RED)`, `getButtons()` bitmask
  (bit0=A, bit1=B, bit2=C, active-low).
* Reference code worth mining (m5stack-quickjs): `main/js_display.c` (esp_lcd + PSRAM
  framebuffer + 5×7 font — NOTE: its text renderer is transposed/garbled, see §6.5), `main/js_input.c`, `main/main.c` (Wi-Fi AP + HTTP file
  server), `main/js_app_loader.c` (init/update/cleanup app contract).

## 9. Hardware specs (unchanged from v1)

* Device: M5Stack Fire · ESP32-D0WDQ6 (dual-core LX6)
* Display: 2" 320x240 ILI9342C-class panel via SPI (pins in §2)
* Flash 16MB (gd) · PSRAM 4MB mapped
* Buttons A/B/C on GPIO 39/38/37 (active-low)
