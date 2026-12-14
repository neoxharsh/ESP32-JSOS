# M5Stack Fire — QuickJS Scriptable OS

A scriptable embedded OS for the M5Stack Fire (ESP32 + ILI9341 320×240 display + PSRAM), 
built on ESP-IDF with QuickJS as the JavaScript runtime.

## Architecture

| Layer | Technology | Purpose |
| --- | --- | --- |
| Kernel | C / ESP-IDF | Bootloader, app manager, ILI9341 driver, input (buttons/touch), LittleFS on 16MB flash |
| Runtime | QuickJS | JS engine with ~2-4MB heap in PSRAM, C API for native bindings to hardware |
| Apps | JavaScript | `ball.js`, `wave.js`, `triangle.js`, `menu.js` — all user scripts on the filesystem |
| Storage | LittleFS (16MB) | Bootloader, kernel binary, JS apps, PNG assets, config |

## Hardware

- **MCU**: ESP32-WROVER (4MB PSRAM)
- **Display**: ILI9341, 320×240, SPI
- **Buttons**: KEY_A (GPIO 39), KEY_B (GPIO 38), KEY_C (GPIO 37)
- **Storage**: 16MB SPI Flash (LittleFS partition)

## Building

```bash
# Set up ESP-IDF v5.x first:
. $IDF_PATH/export.sh

# Build and flash
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

## App Structure

Drop a `.js` file into the `apps/` directory and it auto-runs on boot.
Each app gets access to native bindings:

```javascript
// Example: ball.js
import { display, buttons } from "m5stack";

function loop() {
    display.clear();
    display.fillCircle(x, y, 10, 0xF800);
    if (buttons.isPressed(buttons.KEY_A)) x -= 2;
    if (buttons.isPressed(buttons.KEY_B)) x += 2;
    display.flush();
}

setLoop(loop);
```

## Native JS API (planned)

### `display` module
- `display.width()` / `display.height()` — screen dimensions
- `display.clear([color])` — fill with color (default black)
- `display.fillRect(x, y, w, h, color)` — filled rectangle
- `display.fillRect(x, y, w, h, color)` — alias
- `display.fillCircle(cx, cy, r, color)` — filled circle
- `display.line(x1, y1, x2, y2, color)` — line segment
- `display.text(str, x, y, color, [fontSize])` — draw text
- `display.flush()` — push buffer to screen

### `buttons` module
- `buttons.isPressed(key)` — key is KEY_A, KEY_B, or KEY_C
- `buttons.wasPressed()` / `buttons.wasReleased()` — edge detection

### `m5stack` module
- `m5stack.millis()` — milliseconds since boot
- `m5stack.setLoop(fn)` — register the main loop callback


## Dynamic Native C Modules (`loadNative`)

Compiled Xtensa `.elf` modules in `/storage/` can be loaded at runtime without reflashing the base firmware:

```js
const fire = loadNative("fire.elf");
m5stack.setLoop(() => fire.step());
```

* **Build a module:** `./native_modules/build_module.sh native_modules/my_mod.c`
* **Upload to device:** `curl -X POST "http://m5fire.local/api/upload?name=my_mod.elf" --data-binary @native_modules/my_mod.elf`
* **Included modules:** `fire.elf`, `mandelbrot.elf`, `life.elf`, `ulab_native.elf`, `hello_native.elf`.
