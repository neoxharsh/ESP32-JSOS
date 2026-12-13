// fractal.js — progressive Mandelbrot explorer using display.blitIndexed
//
// Buttons:  B = zoom in (x1.6)   C = zoom out   A = next preset view
//           hold B 1s = return to menu

var PRESETS = [
    { cx: -0.5,    cy: 0.0,    scale: 0.007,   name: "full set" },
    { cx: -0.75,   cy: 0.1,    scale: 0.0008,  name: "seahorse valley" },
    { cx: -1.2507, cy: 0.0201, scale: 0.00008, name: "mini brot" },
    { cx: -0.16,   cy: 1.0405, scale: 0.0012,  name: "spiral" },
    { cx: 0.2825,  cy: 0.01,   scale: 0.00016, name: "elephant valley" },
];
var preset = 0;
var cx = PRESETS[0].cx, cy = PRESETS[0].cy, scale = PRESETS[0].scale;
var W = 160, H = 120, CW = 2;
var buf = new Uint8Array(W * H);
var rowY = 0;
var rendering = true;
var maxIter = 56;
var curIter = 56;
var startMs = m5stack.millis();
var renderMs = 0;

// 256-entry RGB565 palette; index 0 = black (inside set)
var PAL = new Uint16Array(256);
PAL[0] = 0x0000;
for (var i = 1; i < 256; i++) {
    var t = i / 255;
    var r = 0, g = 0, b = 0;
    if (t < 0.25)      { g = Math.round(t * 4 * 255); b = 255; }
    else if (t < 0.5)  { g = 255; b = Math.round((1 - (t - 0.25) * 4) * 255); }
    else if (t < 0.75) { r = Math.round((t - 0.5) * 4 * 255); g = 255; }
    else               { r = 255; g = Math.round((1 - (t - 0.75) * 4) * 200); }
    PAL[i] = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
}

function startRender() {
    buf.fill(0);
    rowY = 0;
    rendering = true;
    startMs = m5stack.millis();
    curIter = Math.min(180, maxIter + Math.round(Math.log2(0.008 / scale) * 6));
}

function stepRows(count) {
    var endY = Math.min(H, rowY + count);
    var hw = W * 0.5, hh = H * 0.5;
    for (var py = rowY; py < endY; py++) {
        var ci0 = cy + (py - hh) * scale;
        var ro = py * W;
        for (var px = 0; px < W; px++) {
            var cr = cx + (px - hw) * scale;
            var zr = 0, zi = 0, it = 0;
            while (it < curIter) {
                var zr2 = zr * zr, zi2 = zi * zi;
                if (zr2 + zi2 > 16) break;
                zi = 2 * zr * zi + ci0;
                zr = zr2 - zi2 + cr;
                it++;
            }
            buf[ro + px] = (it >= curIter) ? 0 : (1 + ((it * 254 / curIter) | 0));
        }
    }
    rowY = endY;
    if (rowY >= H) {
        rendering = false;
        renderMs = m5stack.millis() - startMs;
    }
}

startRender();

function loop() {
    if (buttons.wasPressed(1)) { scale /= 1.6; startRender(); }
    if (buttons.wasPressed(2)) { scale *= 1.6; startRender(); }
    if (buttons.wasPressed(0)) {
        preset = (preset + 1) % PRESETS.length;
        cx = PRESETS[preset].cx; cy = PRESETS[preset].cy; scale = PRESETS[preset].scale;
        startRender();
    }

    if (rendering) {
        stepRows(8);
        display.blitIndexed(0, 0, W, H, CW, buf, PAL);
        display.setText(6, 4, PRESETS[preset].name, 0xFFFF);
        display.setText(6, 20, "zoom " + (0.007 / scale).toFixed(1) + "x  iter " + curIter, 0x7BEF);
        display.setText(165, 226, (rendering ? (Math.round(rowY * 100 / H) + "%") : (renderMs + "ms")) + " B/C:zoom A:view", 0x39E7);
        display.flush();
    }
}

m5stack.setLoop(loop);
console.log("fractal started — B/C zoom, A presets");
