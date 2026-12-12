// pendulum.js — pendulum wave
//
// Buttons:  A = pause/resume   hold B = menu
//
// A row of pendulums with slightly different lengths: each swings with its
// own period, so the row drifts through traveling-wave patterns and briefly
// re-aligns ("the pendulum wave"). Physics is the small-angle solution
// angle = A*cos(2π t / T); no integration, perfectly stable.

var NP = 11;                 // number of pendulums
var T0 = 1.6;                // base period (s)
var DRIFT = 0.085;           // period spread factor
var AMP = 0.62;              // swing amplitude (rad)
var paused = false;
var simTime = 0;             // accumulated swing time (s)
var last = m5stack.millis();

var PIVOT_Y = 34;
var ROD = 150;

function loop() {
    var now = m5stack.millis();
    var dt = (now - last) / 1000;
    last = now;
    if (dt > 0.1) dt = 0.1;

    if (buttons.wasPressed(0)) {
        paused = !paused;
        console.log("pendulum:", paused ? "paused" : "running");
    }
    if (!paused) simTime += dt;

    display.clear(0x0000);

    // support bar
    display.drawLine(10, PIVOT_Y, 310, PIVOT_Y, 0x7BEF);

    for (var i = 0; i < NP; i++) {
        var period = T0 * (1 + i * DRIFT);
        var ang = AMP * Math.cos(2 * Math.PI * simTime / period);
        var pivotX = 24 + i * (272 / (NP - 1));
        var bobX = pivotX + Math.round(ROD * Math.sin(ang));
        var bobY = PIVOT_Y + Math.round(ROD * Math.cos(ang));

        // rod
        display.drawLine(pivotX, PIVOT_Y, bobX, bobY, 0x39E7);
        // pivot
        display.fillCircle(pivotX, PIVOT_Y, 2, 0x7BEF);
        // bob — hue shifts along the row
        var hue = (i * 33) % 360;
        var c = hsvToRgb(hue, 0.9, 1.0);
        display.fillCircle(bobX, bobY, 6, ((c[0] >> 3) << 11) | ((c[1] >> 2) << 5) | (c[2] >> 3));
    }

    display.setText(8, 226, (paused ? "paused" : "swinging") + "   A: pause", 0x39E7);
    display.flush();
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

m5stack.setLoop(loop);
console.log("pendulum wave started");