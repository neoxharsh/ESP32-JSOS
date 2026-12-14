// hello_app.js — Standalone App Template for M5Stack Fire (ESP32-JSOS)
// Upload to: /storage/apps/<category>/hello_app.js
//
// Buttons:
//   A      = toggle NeoPixel accent
//   tap B  = cycle color
//   C      = chirp speaker
//   hold B = return to M5OS menu (handled by apps/main.js at >= 1000 ms)

import { clamp } from "math.js";

try { neopixel.setup(15, 10, 120); } catch (e) {}

var PAL = [0x07FF, 0x07E0, 0xFFE0, 0xF81F];
var colIdx = 0;
var ledsOn = true;
var bDownAt = -1;

function cleanup() {
    try { audio.stop(); } catch (e) {}
    try { neopixel.off(); } catch (e) {}
}

function loop() {
    var now = m5stack.millis();

    if (buttons.wasPressed(0)) ledsOn = !ledsOn;
    if (buttons.wasPressed(2)) {
        try { audio.tone(880, 60); } catch (e) {}
    }

    // Short-tap B (<600ms) acts locally; holding >=850ms cleans up before menu exit
    if (buttons.isPressed(1)) {
        if (bDownAt < 0) bDownAt = now;
        else if (now - bDownAt >= 850) cleanup();
    } else if (bDownAt >= 0) {
        if (now - bDownAt < 600) colIdx = (colIdx + 1) % PAL.length;
        bDownAt = -1;
    }

    if (ledsOn) {
        var pulse = clamp(Math.round(110 + 90 * Math.sin(now * 0.005)), 0, 255);
        neopixel.fill(0, pulse, 200);
    } else {
        neopixel.fill(0, 0, 0);
    }
    neopixel.show();

    display.clear(0x0000);
    display.fillRect(0, 0, 320, 24, 0x0841);
    display.setTextSize(1);
    display.setText(8, 7, "HELLO M5FIRE APP", 0x07FF);

    display.setTextSize(2);
    display.setText(24, 80, "ESP32-JSOS Ready", PAL[colIdx]);
    display.setTextSize(1);
    display.setText(24, 120, "Uptime: " + Math.floor(now / 1000) + "s", 0x7BEF);
    display.setText(24, 138, "LEDs: " + (ledsOn ? "ON" : "OFF"), 0x07E0);

    display.setText(8, 224, "A:LEDs   B:Color   C:Beep   holdB:Menu", 0x39E7);
    display.flush();
}

m5stack.setLoop(loop);
console.log("hello_app started");
