// battery.js — Fire battery tester (IP5306 power IC @ 0x75)
//
// Hardware truth: the Fire has NO battery-voltage ADC. The IP5306 reports a
// coarse 5-step level (0/25/50/75/100%) plus charging/full flags — exactly
// what M5Stack's own libraries expose.
//
// Buttons:  A = clear history   hold B = menu
//
// "Discharge test": leave this app running while you use the Fire (or just
// let it idle); the sparkline at the bottom records the level every 2 s so
// you can watch it step down and spot early shutdown behavior.

var lastPoll = 0;
var st = null;
var hist = [];          // {t, level}
var HIST_MAX = 70;
var histTimer = 0;
var startMs = m5stack.millis();
var minLevel = 101;

function fmtMin(ms) {
    var s = Math.floor(ms / 1000);
    return Math.floor(s / 60) + ":" + (s % 60 < 10 ? "0" : "") + (s % 60);
}

function loop() {
    var now = m5stack.millis();

    if (buttons.wasPressed(0)) {              // A = clear history
        hist = [];
        startMs = now;
        minLevel = 101;
    }

    if (now - lastPoll > 500) {               // poll IP5306 twice a second
        lastPoll = now;
        try { st = power.status(); } catch (e) { st = null; }
    }

    if (now - histTimer > 2000 && st && st.ok) {   // record history
        histTimer = now;
        hist.push({ t: now - startMs, level: st.level });
        if (hist.length > HIST_MAX) hist.shift();
        if (st.level >= 0 && st.level < minLevel) minLevel = st.level;
    }

    display.clear(0x0000);
    display.setText(10, 6, "Battery — IP5306", 0x07FF);
    display.drawLine(8, 22, 312, 22, 0x07FF);

    if (!st || !st.ok) {
        display.setText(10, 70, "IP5306 not responding", 0xF800);
        display.setText(10, 90, "check i2c.scan() finds 0x75", 0x7BEF);
        display.flush();
        return;
    }

    // --- Battery icon ---
    var lvl = st.level;
    var fillC = lvl > 50 ? 0x07E0 : (lvl > 25 ? 0xFFE0 : 0xF800);
    if (st.charging) fillC = 0x07FF;
    display.fillRect(20, 44, 200, 84, 0x2104);          // body outline
    display.fillRect(24, 48, 192, 76, 0x0000);
    display.fillRect(220, 66, 10, 40, 0x2104);          // tip
    if (lvl > 0) {
        var w = Math.round(192 * lvl / 100);
        display.fillRect(24, 48, w, 76, fillC);
    }
    display.setText(80, 70, (lvl < 0 ? "??" : lvl) + "%",
                    lvl < 0 ? 0xF800 : 0x0000);

    // --- Status lines ---
    var y = 140;
    display.setText(240, 44, st.charging ? "CHRG" : "BAT",
                    st.charging ? 0x07FF : 0x7BEF);
    if (st.full) display.setText(240, 60, "FULL", 0x07E0);
    display.setText(240, 80, "run " + fmtMin(now - startMs), 0x7BEF);
    display.setText(240, 96, "min " + (minLevel > 100 ? "--" : minLevel + "%"), 0x7BEF);

    // --- Sparkline history ---
    if (hist.length > 1) {
        display.setText(16, 142, "level history (2 s samples)", 0x7BEF);
        display.drawLine(16, 214, 304, 214, 0x2104);
        var px = 16, py = 0;
        for (var i = 0; i < hist.length; i++) {
            var x = 16 + Math.round(i * 288 / (HIST_MAX - 1));
            var yy = 214 - Math.round(hist[i].level * 20 / 100);
            if (i > 0) display.drawLine(px, py, x, yy, 0x07E0);
            px = x; py = yy;
        }
    } else {
        display.setText(16, 142, "recording history...", 0x7BEF);
    }

    display.setText(10, 222, "A:clear  hold B:menu", 0x39E7);
    display.flush();
}

m5stack.setLoop(loop);
console.log("battery demo started");