// neopixel.js — the Fire's built-in LED bar
//
// Hardware truth: the M5Stack Fire has 10x SK6812 RGB LEDs on GPIO15
// (official spec; M5GO base "LED strip SIG pin"). External strips work too:
// neopixel.setup(gpio, count, brightness?).
//
// Buttons:  A = next effect   hold B = menu
//
// Effects: rainbow wave / theater chase / color cycle / sparkle / off.
// The screen mirrors the strip state so you can verify what was sent.

neopixel.setup(15, 10, 140);

var NUM = neopixel.count();   // 10 on the Fire
var mode = 0;
var MODES = ["rainbow wave", "theater chase", "color cycle", "sparkle", "off"];
var t = 0;
var sparkle = [];
for (var i = 0; i < NUM; i++) sparkle.push(0);

// h: 0..360, s/v: 0..1 -> [r,g,b] 0..255
function hsv(h, s, v) {
    var c = v * s;
    var x = c * (1 - Math.abs((h / 60) % 2 - 1));
    var m = v - c;
    var r = 0, g = 0, b = 0;
    if (h < 60)       { r = c; g = x; }
    else if (h < 120) { r = x; g = c; }
    else if (h < 180) { g = c; b = x; }
    else if (h < 240) { g = x; b = c; }
    else if (h < 300) { r = x; b = c; }
    else              { r = c; b = x; }
    return [Math.round((r + m) * 255), Math.round((g + m) * 255), Math.round((b + m) * 255)];
}

function to565(rgb) {
    return ((rgb[0] >> 3) << 11) | ((rgb[1] >> 2) << 5) | (rgb[2] >> 3);
}

function loop() {
    var now = m5stack.millis();
    t = (t + 1) % 360;

    if (buttons.wasPressed(0)) {
        mode = (mode + 1) % MODES.length;
        console.log("neopixel mode:", MODES[mode]);
    }

    neopixel.clear();
    var cols = [];
    for (var i = 0; i < NUM; i++) cols.push([0, 0, 0]);

    if (mode === 0) {                       // rainbow wave
        for (var i = 0; i < NUM; i++) cols[i] = hsv((t * 3 + i * 36) % 360, 1.0, 0.7);
    } else if (mode === 1) {                // theater chase
        var ph = Math.floor(now / 120) % 3;
        for (var i = 0; i < NUM; i++) {
            if (i % 3 === ph) cols[i] = hsv((t * 2) % 360, 1.0, 0.7);
        }
    } else if (mode === 2) {                // color cycle
        var c = hsv((t * 2) % 360, 1.0, 0.7);
        for (var i = 0; i < NUM; i++) cols[i] = c;
    } else if (mode === 3) {                // sparkle
        if (now % 90 < 20) sparkle[Math.floor(Math.random() * NUM)] = 255;
        for (var i = 0; i < NUM; i++) {
            var v = sparkle[i];
            cols[i] = [v, v, v];
            sparkle[i] = Math.round(v * 0.82);
        }
    }
    // mode 4 = off (cols stay black)

    for (var i = 0; i < NUM; i++) {
        neopixel.setPixel(i, cols[i][0], cols[i][1], cols[i][2]);
    }
    neopixel.show();   // returns false if the previous frame is still sending

    // --- Screen: title, LED mirror, mode ---
    display.clear(0x0000);
    display.setText(10, 6, "NeoPixel — Fire LED bar", 0x07FF);
    display.drawLine(8, 22, 312, 22, 0x07FF);
    display.setText(10, 30, "GPIO15 x " + NUM + " SK6812 — " + MODES[mode], 0xFFFF);

    var bw = Math.floor(288 / NUM);
    for (var i = 0; i < NUM; i++) {
        display.fillRect(16 + i * bw, 60, bw - 3, 40, to565(cols[i]));
    }

    // Bigger preview of LED 0..2
    for (var i = 0; i < 3 && i < NUM; i++) {
        display.fillRect(60 + i * 70, 116, 60, 60, to565(cols[i]));
    }

    display.setText(10, 190, "A: next effect", 0xFFE0);
    display.setText(10, 210, "hold B: menu", 0x7BEF);
    display.flush();
}

m5stack.setLoop(loop);
console.log("neopixel demo started:", NUM, "LEDs on GPIO15");