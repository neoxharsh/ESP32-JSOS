// orbit.js — mini solar system
//
// Buttons:  A = toggle speed   hold B = menu
//
// A sun with planets on circular orbits (Kepler-ish: outer planets slower).
// One planet has a moon. Pure trig — cheap and calm to watch.

var CX = 160, CY = 118;
var speedMul = 1;
var SPEED_NAMES = ["1x", "2.5x", "0.4x"];
var SPEED_VALS = [1.0, 2.5, 0.4];
var speedIdx = 0;

// name, orbit radius, angular speed (rad/s at 1x), color, radius px
var PLANETS = [
    ["Me",  26, 1.60, 0xAAAA, 2],
    ["Ve",  42, 1.15, 0xFD20, 3],
    ["Ea",  60, 0.90, 0x04DF, 3],
    ["Ma",  80, 0.72, 0xF800, 3],
    ["Ju", 104, 0.38, 0xFECC, 6],
];
var ang = [];
for (var i = 0; i < PLANETS.length; i++) ang.push(Math.random() * 6.28);
var moonAng = 0;

var last = m5stack.millis();

function loop() {
    var now = m5stack.millis();
    var dt = (now - last) / 1000;
    last = now;
    if (dt > 0.1) dt = 0.1;

    if (buttons.wasPressed(0)) {
        speedIdx = (speedIdx + 1) % SPEED_NAMES.length;
        console.log("orbit speed:", SPEED_NAMES[speedIdx]);
    }

    display.clear(0x0000);

    // orbit rings
    for (var i = 0; i < PLANETS.length; i++) {
        display.drawCircle(CX, CY, PLANETS[i][1], 0x2104);
    }

    // sun (gently pulsing)
    var pulse = 9 + Math.round(1.5 * Math.sin(now / 400));
    display.fillCircle(CX, CY, pulse + 2, 0xFC00);
    display.fillCircle(CX, CY, pulse, 0xFFE0);

    // planets
    for (var i = 0; i < PLANETS.length; i++) {
        var p = PLANETS[i];
        ang[i] += p[2] * SPEED_VALS[speedIdx] * dt;
        var x = Math.round(CX + p[1] * Math.cos(ang[i]));
        var y = Math.round(CY + p[1] * Math.sin(ang[i]) * 0.62);  // squashed = tilted view
        display.fillCircle(x, y, p[4], p[3]);

        // moon around Jupiter (index 4)
        if (i === 4) {
            moonAng += 3.2 * SPEED_VALS[speedIdx] * dt;
            var mx = Math.round(x + 11 * Math.cos(moonAng));
            var my = Math.round(y + 11 * Math.sin(moonAng) * 0.62);
            display.fillCircle(mx, my, 1, 0xAAAA);
        }
    }

    display.setText(8, 226, "speed " + SPEED_NAMES[speedIdx] + "   A: change", 0x39E7);
    display.flush();
}

m5stack.setLoop(loop);
console.log("orbit started");