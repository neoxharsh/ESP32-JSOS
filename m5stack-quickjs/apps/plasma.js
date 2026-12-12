// plasma.js — classic plasma color field
//
// Buttons:  A = cycle palette   hold B = menu
//
// Four interfering sine waves evaluated on an 8px grid, mapped through a
// 256-color palette (precomputed once). The math is simple; the result is
// the demake-classic look.

var CW = 8;                       // cell size
var GW = 40, GH = 30;             // grid (320/8, 240/8)
var t = 0;
var paletteIdx = 0;
var PALETTES = 4;

// Precompute palettes (RGB565)
var pals = [];
function buildPalettes() {
    for (var p = 0; p < PALETTES; p++) {
        var arr = new Array(256);
        for (var i = 0; i < 256; i++) {
            var v = i / 255;
            var r, g, b;
            if (p === 0) {           // rainbow
                var h = v * 360;
                var c = hsvToRgb(h, 1, 1);
                r = c[0]; g = c[1]; b = c[2];
            } else if (p === 1) {    // fire
                r = Math.min(255, v * 510);
                g = Math.max(0, Math.min(255, (v - 0.33) * 510));
                b = Math.max(0, (v - 0.8) * 510);
            } else if (p === 2) {    // ocean
                r = Math.max(0, (v - 0.6) * 510);
                g = Math.max(0, (v - 0.2) * 400);
                b = Math.min(255, v * 420);
            } else {                 // grayscale
                r = g = b = v * 255;
            }
            arr[i] = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
        }
        pals.push(arr);
    }
}

function hsvToRgb(h, s, v) {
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
buildPalettes();

var NAMES = ["rainbow", "fire", "ocean", "gray"];

function loop() {
    if (buttons.wasPressed(0)) {
        paletteIdx = (paletteIdx + 1) % PALETTES;
        console.log("plasma palette:", NAMES[paletteIdx]);
    }

    t += 0.045;
    var pal = pals[paletteIdx];
    for (var gy = 0; gy < GH; gy++) {
        var y = gy * CW;
        for (var gx = 0; gx < GW; gx++) {
            var x = gx * CW;
            var v = Math.sin(x * 0.045 + t)
                  + Math.sin(y * 0.06 - t * 1.3)
                  + Math.sin((x + y) * 0.035 + t * 0.7)
                  + Math.sin(Math.sqrt((x - 160) * (x - 160) + (y - 120) * (y - 120)) * 0.06 - t);
            // v in [-4, 4] -> 0..255
            var idx = Math.round((v + 4) * 31.875);
            if (idx < 0) idx = 0; if (idx > 255) idx = 255;
            display.fillRect(x, y, CW, CW, pal[idx]);
        }
    }
    display.fillRect(4, 222, 250, 16, 0x0000);
    display.setText(8, 226, "plasma: " + NAMES[paletteIdx] + "   A: palette", 0xFFFF);
    display.flush();
}

m5stack.setLoop(loop);
console.log("plasma started");