// fractal.js — Mandelbrot explorer
//
// Buttons:  B = zoom in (x1.6)   C = zoom out   A = next preset view
//           hold B... (short taps zoom; 1s hold still exits to menu)
//
// Renders once per view change (~100-300 ms blocking — it's a fractal).
// Color = smooth iteration count mapped through a palette.

var PRESETS = [
    { cx: -0.5,    cy: 0.0,    scale: 0.0035, name: "full set" },
    { cx: -0.75,   cy: 0.1,    scale: 0.0004, name: "seahorse valley" },
    { cx: -1.2507, cy: 0.0201, name: "mini brot", scale: 0.00004 },
    { cx: -0.16,   cy: 1.0405, scale: 0.0006, name: "spiral" },
    { cx: 0.2825,  cy: 0.01,   scale: 0.00008, name: "elephant valley" },
];
var preset = 0;
var cx = PRESETS[0].cx, cy = PRESETS[0].cy, scale = PRESETS[0].scale;
var W = 320, H = 240;
var dirty = true;
var maxIter = 60;
var renderMs = 0;

function palette(i, n) {
    // i: iteration, n: max — smooth-ish blue->cyan->white->yellow->red ramp
    var t = i / n;
    if (t >= 1) return 0x0000;                    // inside the set: black
    var r, g, b;
    if (t < 0.25)      { r = 0;          g = Math.round(t * 4 * 255); b = 255; }
    else if (t < 0.5)  { r = 0;          g = 255;                    b = Math.round((1 - (t - 0.25) * 4) * 255); }
    else if (t < 0.75) { r = Math.round((t - 0.5) * 4 * 255); g = 255; b = 0; }
    else               { r = 255; g = Math.round((1 - (t - 0.75) * 4) * 200); b = 0; }
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
}

function render() {
    var t0 = m5stack.millis();
    var iter = Math.min(200, maxIter + Math.round(Math.log2(0.004 / scale) * 6));
    for (var py = 0; py < H; py++) {
        var ci0 = cy + (py - H / 2) * scale;
        for (var px = 0; px < W; px++) {
            var cr = cx + (px - W / 2) * scale;
            var zr = 0, zi = 0, i = 0;
            while (i < iter) {
                var zr2 = zr * zr, zi2 = zi * zi;
                if (zr2 + zi2 > 16) break;
                zi = 2 * zr * zi + ci0;
                zr = zr2 - zi2 + cr;
                i++;
            }
            if (i < iter) {
                // smooth color: use the escape iteration
                display.setPixel(px, py, palette(i, iter));
            } else {
                display.setPixel(px, py, 0x0000);
            }
        }
    }
    renderMs = m5stack.millis() - t0;
    dirty = false;
}

function loop() {
    if (buttons.wasPressed(1)) { scale /= 1.6; dirty = true; }   // B: zoom in
    if (buttons.wasPressed(2)) { scale *= 1.6; dirty = true; }   // C: zoom out
    if (buttons.wasPressed(0)) {                                  // A: preset
        preset = (preset + 1) % PRESETS.length;
        cx = PRESETS[preset].cx; cy = PRESETS[preset].cy; scale = PRESETS[preset].scale;
        dirty = true;
    }

    if (dirty) {
        display.clear(0x0000);
        display.flush();              // show something while rendering
        render();
    }

    // HUD (overdrawn each frame — cheap compared to rendering)
    display.setText(6, 4, PRESETS[preset].name, 0xFFFF);
    display.setText(6, 20, "zoom " + (0.0035 / scale).toFixed(1) + "x  iter~" +
                    Math.min(200, maxIter + Math.round(Math.log2(0.004 / scale) * 6)), 0x7BEF);
    display.setText(180, 226, renderMs + "ms  B/C:zoom A:view", 0x39E7);
    display.flush();
}

m5stack.setLoop(loop);
console.log("fractal started — B/C zoom, A presets");