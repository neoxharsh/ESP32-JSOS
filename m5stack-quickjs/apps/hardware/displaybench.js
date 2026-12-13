// displaybench.js — display power showcase + performance benchmarks
//
// Buttons:  A = start / run again   hold B = menu
//
// Part 1 — VISUAL SHOWCASE (auto-cycles): color bars, animated gradient,
//          text-size ramp, primitive gallery.
// Part 2 — BENCHMARKS: framebuffer fill rate, SPI flush fps, setPixel /
//          setText / drawLine throughput (numbers on screen + serial).

var phase = 0;              // 0=idle, 1=showcase, 3=results
var results = [];
var showStart = 0;
var SHOW_LEN = 1600;        // ms per showcase slide

function fmtMBps(bytes, ms) {
    if (ms <= 0) return "?";
    return (bytes / 1024 / 1024 / (ms / 1000)).toFixed(1);
}

// ---------- Part 1: visual showcase ----------

function slideBars() {
    // SMPTE-ish color bars + gray ramp
    var bars = [0xFFFF, 0xFFE0, 0x07FF, 0x07E0, 0xF81F, 0xF800, 0x001F];
    var w = Math.floor(display.width / bars.length);
    for (var i = 0; i < bars.length; i++) {
        display.fillRect(i * w, 0, w, 150, bars[i]);
    }
    var grays = [0x0000, 0x4208, 0x8410, 0xC618, 0xFFFF];
    var gw = Math.floor(display.width / grays.length);
    for (var i = 0; i < grays.length; i++) {
        display.fillRect(i * gw, 150, gw, 50, grays[i]);
    }
    display.setText(10, 212, "1/4  COLOR BARS + GRAY RAMP", 0x0000);
}

function slideGradient(t) {
    // animated horizontal hue gradient (8px stripes)
    var n = Math.floor(display.width / 8);
    for (var i = 0; i < n; i++) {
        var h = (t + i * (360 / n)) % 360;
        var c = hsvToRgb(h, 1.0, 1.0);
        display.fillRect(i * 8, 0, 8, 190, ((c[0] >> 3) << 11) | ((c[1] >> 2) << 5) | (c[2] >> 3));
    }
    display.setText(10, 200, "2/4  ANIMATED GRADIENT", 0xFFFF);
}

function slideText() {
    display.setTextSize(1);
    var y = 12;
    var msgs = ["Size 1", "Size 2", "Size 3", "Size 4", "Size 5", "Size 6"];
    for (var s = 1; s <= 6; s++) {
        display.setTextSize(s);
        display.setText(12, y, msgs[s - 1] + "  M5OS", (0x07E0 + s * 0x1111) & 0xFFFF);
        y += s * 11 + 4;
        if (y > 220) break;
    }
    display.setTextSize(1);
}

function slidePrimitives() {
    display.clear(0x0000);
    // lines fan
    for (var i = 0; i < 24; i++) {
        display.drawLine(160, 120, Math.round(160 + 150 * Math.cos(i * 0.26)),
                         Math.round(120 + 110 * Math.sin(i * 0.26)), 0x2104 + (i * 0x999) & 0xFFFF);
    }
    // circles
    for (var r = 10; r <= 50; r += 10) display.drawCircle(60, 60, r, 0x07E0);
    // nested rects
    for (var k = 0; k < 5; k++) {
        var x = 200 + k * 8, y = 30 + k * 6;
        display.drawLine(x, y, x + 90 - k * 16, y, 0xF800);
        display.drawLine(x, y + 50 - k * 12, x + 90 - k * 16, y + 50 - k * 12, 0x001F);
        display.drawLine(x, y, x, y + 50 - k * 12, 0x07E0);
        display.drawLine(x + 90 - k * 16, y, x + 90 - k * 16, y + 50 - k * 12, 0xFFE0);
    }
    // pixel scatter
    var PAL = [0xF800, 0x07E0, 0x001F, 0xFFE0, 0xF81F, 0x07FF, 0xFD20, 0xAAAA];
    for (var p = 0; p < 400; p++) {
        display.setPixel((p * 7919) % display.width, (p * 104729) % display.height,
                         PAL[p & 7]);
    }
    display.setText(10, 212, "4/4  LINES + CIRCLES + RECTS + PIXELS", 0xFFFF);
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

// ---------- Part 2: benchmarks ----------

function runBench() {
    results = [];

    display.setTextSize(1);
    display.setText(10, 100, "Test 1/5: framebuffer fill...", 0xFFE0);
    display.flush();
    var N = 50, t0 = m5stack.millis();
    for (var i = 0; i < N; i++) display.fillRect(0, 0, display.width, display.height, 0x001F);
    var ms = m5stack.millis() - t0;
    var bytes = N * display.width * display.height * 2;
    results.push(["FB fill (" + N + "x full)", fmtMBps(bytes, ms) + " MB/s", ms + " ms"]);
    console.log("bench FB fill:", fmtMBps(bytes, ms), "MB/s");

    display.clear(0x0000);
    display.setText(10, 100, "Test 2/5: SPI flush rate...", 0xFFE0);
    display.flush();
    N = 10; t0 = m5stack.millis();
    for (var i = 0; i < N; i++) {
        display.clear(0x18E0 % 0x10000);
        display.flush();
    }
    ms = m5stack.millis() - t0;
    bytes = N * display.width * display.height * 2;
    results.push(["Flush (" + N + " frames)", (N / (ms / 1000)).toFixed(1) + " fps",
                  fmtMBps(bytes, ms) + " MB/s"]);
    console.log("bench flush:", (N / (ms / 1000)).toFixed(1), "fps");

    display.clear(0x0000);
    display.setText(10, 100, "Test 3/5: setPixel...", 0xFFE0);
    display.flush();
    N = 20000; t0 = m5stack.millis();
    for (var i = 0; i < N; i++) {
        display.setPixel((i * 7919) % display.width, (i * 104729) % display.height,
                         (i & 0xF800) | ((i << 5) & 0x7E0) | ((i << 10) & 0x1F));
    }
    ms = m5stack.millis() - t0;
    results.push(["setPixel (" + N + ")", Math.round(N / (ms / 1000)).toLocaleString() + "/s", ms + " ms"]);
    console.log("bench setPixel:", Math.round(N / (ms / 1000)), "/s");

    display.clear(0x0000);
    display.setText(10, 100, "Test 4/5: setText...", 0xFFE0);
    display.flush();
    N = 300; t0 = m5stack.millis();
    for (var i = 0; i < N; i++) {
        display.setText(10, (i % 20) * 11, "The quick brown fox jumps", 0xFFFF);
    }
    ms = m5stack.millis() - t0;
    results.push(["setText (" + N + ")", Math.round(N / (ms / 1000)).toLocaleString() + "/s", ms + " ms"]);
    console.log("bench setText:", Math.round(N / (ms / 1000)), "/s");

    display.clear(0x0000);
    display.setText(10, 100, "Test 5/5: drawLine...", 0xFFE0);
    display.flush();
    N = 300; t0 = m5stack.millis();
    for (var i = 0; i < N; i++) {
        display.drawLine(0, i % display.height, display.width - 1, (i * 3) % display.height, 0x07E0);
    }
    ms = m5stack.millis() - t0;
    results.push(["drawLine (" + N + ")", Math.round(N / (ms / 1000)).toLocaleString() + "/s", ms + " ms"]);
    console.log("bench drawLine:", Math.round(N / (ms / 1000)), "/s");

    console.log("=== display bench complete ===");
}

// ---------- main loop ----------

function loop() {
    var now = m5stack.millis();

    if (phase === 0 || phase === 3) {
        if (buttons.wasPressed(0)) {
            phase = 1;
            showStart = now;
        }
    }

    if (phase === 0) {
        display.clear(0x0000);
        display.setText(10, 6, "Display showcase + bench", 0x07FF);
        display.drawLine(8, 22, 312, 22, 0x07FF);
        display.setText(30, 90, "Press A to start", 0xFFFF);
        display.setText(30, 110, "visual demo, then metrics", 0x7BEF);
        display.setText(10, 226, "hold B: menu", 0x7BEF);
        display.flush();
        return;
    }

    if (phase === 1) {
        var el = now - showStart;
        var slide = Math.floor(el / SHOW_LEN);
        if (slide >= 4) {
            runBench();
            phase = 3;
        } else {
            display.clear(0x0000);
            if (slide === 0) slideBars();
            else if (slide === 1) slideGradient((el % SHOW_LEN) / SHOW_LEN * 360);
            else if (slide === 2) slideText();
            else slidePrimitives();
            display.flush();
        }
    }

    if (phase === 3) {
        display.clear(0x0000);
        display.setTextSize(1);
        display.setText(10, 6, "Benchmark results", 0x07FF);
        display.drawLine(8, 22, 312, 22, 0x07FF);
        var y = 34;
        for (var i = 0; i < results.length; i++) {
            display.setText(12, y, results[i][0], 0x7BEF);
            display.setText(150, y, results[i][1], 0x07E0);
            display.setText(248, y, results[i][2], 0x39E7);
            y += 20;
        }
        display.drawLine(8, y + 2, 312, y + 2, 0x2104);
        display.setText(12, y + 10, "A: run again", 0xFFE0);
        display.setText(10, 226, "hold B: menu", 0x7BEF);
        display.flush();
    }
}

m5stack.setLoop(loop);
console.log("displaybench ready — press A");