// progress.js — reusable LED bar progress demo (neopixel.progress)
//
// Any app can call the built-in helper directly (no setup required, or call
// neopixel.setup(15, 10, brightness) first to override brightness):
//   neopixel.progress(pct)                           // default teal-green
//   neopixel.progress(pct, r, g, b)                  // custom foreground
//   neopixel.progress(pct, r, g, b, bgR, bgG, bgB)   // custom bg track
//
// Buttons: A = pause/step   C = cycle theme   hold B = menu

neopixel.setup(15, 10, 140);

var THEMES = [
    { name: "Teal",       fg: [0, 210, 130], bg: [0, 10, 18],   c565: 0x0690 },
    { name: "Amber/Blue", fg: [255, 160, 0], bg: [0, 12, 48],   c565: 0xFD00 },
    { name: "Cyan",       fg: [0, 180, 255], bg: [8, 8, 8],     c565: 0x05BF },
    { name: "Health",     fg: null,          bg: [12, 0, 0],    c565: 0x07E0 },
];

var themeIdx = 0;
var pct = 0;
var dir = 1;
var paused = false;
var lastTick = m5stack.millis();

function themeColor(t, p) {
    if (t.fg) return t.fg;
    if (p < 30) return [255, 30, 0];
    if (p < 70) return [255, 190, 0];
    return [0, 230, 60];
}

function loop() {
    var now = m5stack.millis();
    if (buttons.wasPressed(0)) {
        if (paused) {
            pct = (pct + 10) % 110;
            if (pct > 100) pct = 0;
        } else {
            paused = true;
        }
    }
    if (buttons.wasPressed(2)) {
        if (paused) paused = false;
        else themeIdx = (themeIdx + 1) % THEMES.length;
    }

    if (!paused && now - lastTick >= 40) {
        lastTick = now;
        pct += dir * 1.5;
        if (pct >= 100) { pct = 100; dir = -1; }
        else if (pct <= 0) { pct = 0; dir = 1; }
    }

    var t = THEMES[themeIdx];
    var fg = themeColor(t, pct);
    var bg = t.bg;
    neopixel.progress(pct, fg[0], fg[1], fg[2], bg[0], bg[1], bg[2]);

    display.clear(0x0000);
    display.setText(10, 10, "LED PROGRESS DEMO", 0x07FF);
    display.drawLine(8, 26, 312, 26, 0x07FF);

    display.setTextSize(2);
    display.setText(20, 48, Math.round(pct) + "%", 0xFFFF);
    display.setTextSize(1);
    display.setText(130, 56, "Theme: " + t.name, 0xFFE0);
    if (paused) display.setText(250, 56, "PAUSED", 0xF800);

    // Matching on-screen bar
    display.fillRect(20, 96, 280, 24, 0x2104);
    var fillW = Math.round((pct / 100) * 276);
    if (fillW > 0) {
        var col = ((fg[0] >> 3) << 11) | ((fg[1] >> 2) << 5) | (fg[2] >> 3);
        display.fillRect(22, 98, fillW, 20, col);
    }

    display.setText(16, 144, "neopixel.progress(pct, r,g,b, bgR,bgG,bgB)", 0x9CF);
    display.setText(16, 164, "Sub-pixel smoothing across 10 SK6812 LEDs", 0x7BEF);
    display.setText(16, 206, paused ? "A:+10%  C:resume  hold B:menu"
                                    : "A:pause C:theme   hold B:menu", 0xFFE0);
    display.flush();
}

m5stack.setLoop(loop);
console.log("progress demo started");
