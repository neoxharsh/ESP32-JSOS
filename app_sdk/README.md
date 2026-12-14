# M5Stack Fire App SDK (`ESP32-JSOS`)

Standalone SDK for developing **JavaScript apps** and **Native C (`.elf`) modules** for the M5Stack Fire running ESP32-JSOS — **zero firmware source code or ESP-IDF project tree required**.

## Directory Layout

```
app_sdk/
├── README.md                    # This overview & quick start
├── docs/
│   ├── JS_APP_GUIDE.md          # Complete JavaScript, ES6 module, HTTP/REPL & Web API guide
│   └── NATIVE_MODULE_GUIDE.md   # Complete Native C (.elf) guide, C hardware APIs & constraints
├── include/                     # Self-contained C headers (QuickJS + all js_*.h + esp_err/timer)
├── lib/                         # Precompiled native .elf modules & ES6 JS libraries for /storage/lib/
├── symbols/
│   └── exported_symbols.txt     # Exact 182 symbols exported by the firmware's ELF loader
├── scripts/
│   ├── build_native.sh          # Standalone compiler + size check + symbol audit
│   └── deploy.sh                # HTTP uploader + optional reboot & hot-run helper
└── templates/
    ├── hello_app.js             # Starter JS app template
    └── hello_native.c           # Starter Native C module template
```

> **About linking & "DLLs":** On ESP32-JSOS, native modules are compiled as position-independent shared ELF binaries (`-fPIC -shared -nostdlib`) and dynamically linked on the device by `espressif/elf_loader` against the firmware's built-in symbol table (`symbols/exported_symbols.txt`). No PC-side `.dll`, `.so`, or `.a` import library is required—`scripts/build_native.sh` automatically verifies your compiled `.elf` against `exported_symbols.txt` so missing symbols are caught before uploading.

---

## Quick Start 1 — Build & Run a JavaScript App

1. Copy [hello_app.js](templates/hello_app.js) to your own file (e.g., `my_app.js`).
2. Upload & run immediately on your Fire (via `m5fire.local` or its Wi-Fi IP):
   ```bash
   ./scripts/deploy.sh my_app.js apps/tools --run tools/my_app.js
   # Or specify IP explicitly:
   M5FIRE_HOST=192.168.0.239 ./scripts/deploy.sh my_app.js apps/tools --run tools/my_app.js
   ```
3. See [docs/JS_APP_GUIDE.md](docs/JS_APP_GUIDE.md) for all JS APIs (`display`, `buttons`, `imu`, `mag`, `neopixel`, `audio`, `wifi`, `ble`, `mqtt`, `net`, `crypto`, `fs`, `sd`, `timers`, `services`).

---

## Quick Start 2 — Build & Run a Native C (`.elf`) Module

1. Copy [hello_native.c](templates/hello_native.c) to `my_mod.c`.
2. Compile with `xtensa-esp32-elf-gcc` (only the Xtensa cross-compiler toolchain in `$PATH` or standard `~/esp-idf` install is needed):
   ```bash
   ./scripts/build_native.sh my_mod.c
   ```
   The script compiles `my_mod.elf`, prints RAM/ROM sizes, and validates every undefined symbol against `symbols/exported_symbols.txt`.
3. Upload the `.elf` to `/storage/lib/` (use `--reboot` if replacing a previously loaded `.elf` in RAM):
   ```bash
   ./scripts/deploy.sh my_mod.elf lib --reboot
   ```
4. Load and call it from any JS app:
   ```javascript
   var mod = loadNative("lib/my_mod.elf");
   mod.drawBand(m5stack.millis());
   display.flush();
   ```
5. Read [docs/NATIVE_MODULE_GUIDE.md](docs/NATIVE_MODULE_GUIDE.md) for all C APIs and Xtensa FPU/SRAM rules.

---

## Included Prebuilt Libraries (`lib/`)

Copy any of these to `/storage/lib/` on the device if your app uses them:
- **ES6 JS Modules:** `math.js` (3D vectors, lerp, stats), `ui.js` (header/footer/bars/sparkline), `led_impact.js` (directional wall-bounce NeoPixels)
- **Native ELF Modules:** `ulab_native.elf` (vector math), `spectrum.elf` (8 kHz 128-pt FFT mic spectrum + VU), `hello_native.elf` (minimal example)
