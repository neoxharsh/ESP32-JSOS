// fractal.js — native 320x240 Mandelbrot explorer via /storage/mandelbrot.elf
//
// Buttons:  B = zoom in (x1.6)   C = zoom out   A = next preset view
//           hold B 1s = return to menu

var mandel = loadNative("lib/mandelbrot.elf");

var PRESETS = [
    { cx: -0.5,    cy: 0.0,    scale: 3.2,   name: "full set" },
    { cx: -0.75,   cy: 0.1,    scale: 0.25,  name: "seahorse valley" },
    { cx: -1.2507, cy: 0.0201, scale: 0.025, name: "mini brot" },
    { cx: -0.16,   cy: 1.0405, scale: 0.38,  name: "spiral" },
    { cx: 0.2825,  cy: 0.01,   scale: 0.05,  name: "elephant valley" },
];
var preset = 0;
var cx = PRESETS[0].cx, cy = PRESETS[0].cy, scale = PRESETS[0].scale;
var maxIter = 64;

function renderView() {
    var t0 = m5stack.millis();
    var iters = Math.min(256, maxIter + Math.round(Math.log2(3.2 / scale) * 10));
    mandel.render(Math.round(cx * 1e6), Math.round(cy * 1e6), Math.round(scale * 1e6), iters);
    var dt = m5stack.millis() - t0;
    display.setText(4, 2, PRESETS[preset].name + " " + dt + "ms", 0xFFFF);
    display.setText(4, 224, "A:preset B:in C:out", 0xAD55);
    display.flush();
}

renderView();

function loop() {
    if (buttons.wasPressed(0)) {
        preset = (preset + 1) % PRESETS.length;
        cx = PRESETS[preset].cx;
        cy = PRESETS[preset].cy;
        scale = PRESETS[preset].scale;
        renderView();
    } else if (buttons.wasPressed(1)) {
        scale /= 1.6;
        renderView();
    } else if (buttons.wasPressed(2)) {
        scale *= 1.6;
        renderView();
    }
}

m5stack.setLoop(loop);
console.log("fractal (native) started");
