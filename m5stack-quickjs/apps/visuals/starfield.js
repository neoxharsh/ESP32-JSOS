// starfield.js — 3D starfield fly-through
//
// Buttons:  A = cycle speed (cruise/warp/ HyperSlOW)   hold B = menu
//
// Classic perspective projection: each star has (x, y, z); screen position
// = center + (x/z, y/z) * focal. Stars that pass the camera respawn far
// away. Brightness/size grow as they approach.

var W = 320, H = 240, CX = 160, CY = 120;
var NSTARS = 130;
var sx = [], sy = [], sz = [];
var SPEEDS = [0.004, 0.010, 0.025];
var SPEED_NAMES = ["cruise", "fast", "warp"];
var speedIdx = 1;

for (var i = 0; i < NSTARS; i++) {
    sx.push(Math.random() * 2 - 1);
    sy.push(Math.random() * 2 - 1);
    sz.push(Math.random() * 0.9 + 0.1);
}

var last = m5stack.millis();

function loop() {
    var now = m5stack.millis();
    var dt = now - last;
    last = now;

    if (buttons.wasPressed(0)) {
        speedIdx = (speedIdx + 1) % SPEEDS.length;
        console.log("starfield speed:", SPEED_NAMES[speedIdx]);
    }

    display.clear(0x0000);
    var sp = SPEEDS[speedIdx];
    for (var i = 0; i < NSTARS; i++) {
        sz[i] -= sp * dt / 16;
        if (sz[i] <= 0.02) {
            // respawn far away
            sz[i] = 1.0;
            sx[i] = Math.random() * 2 - 1;
            sy[i] = Math.random() * 2 - 1;
            continue;
        }
        var px = Math.round(CX + (sx[i] / sz[i]) * 130);
        var py = Math.round(CY + (sy[i] / sz[i]) * 100);
        if (px < 0 || px >= W || py < 0 || py >= H) continue;
        // brightness by proximity
        var b = 1.0 - sz[i];                 // 0 (far) .. ~1 (near)
        var c;
        if (b > 0.75)      c = 0xFFFF;       // white-hot
        else if (b > 0.5)  c = 0xC618;       // light gray
        else if (b > 0.25) c = 0x8410;       // gray
        else               c = 0x4208;       // dim
        var s = b > 0.6 ? 2 : 1;
        display.fillRect(px, py, s, s, c);
    }

    display.setText(8, 226, "speed: " + SPEED_NAMES[speedIdx] + "   A: change", 0x39E7);
    display.flush();
}

m5stack.setLoop(loop);
console.log("starfield started");