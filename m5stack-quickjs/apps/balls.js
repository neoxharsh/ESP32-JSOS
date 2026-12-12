// balls.js — bouncing balls you steer by TILTING the Fire (IMU gravity)
//
// Buttons:  A = add ball (max 24)   C = reset   hold B = menu
//
// The IMU's accelerometer becomes the gravity vector: tilt right and the
// balls roll right. Ball-ball collisions are included. This doubles as a
// live IMU demo — watch the accel readout change as you tilt.

var imuOk = false;
try { imuOk = imu.setup(); } catch (e) { imuOk = false; }

// Sign tuning if the balls steer the wrong way on your unit:
var GX = 1, GY = -1;

var MAXB = 24;
var bx = [], by = [], bvx = [], bvy = [], br = [], bc = [];
var COLORS = [0xF800, 0x07E0, 0x001F, 0xFFE0, 0xF81F, 0x07FF, 0xFD20, 0x9AFC];
var last = m5stack.millis();

function addBall() {
    if (bx.length >= MAXB) return;
    bx.push(20 + Math.random() * 280);
    by.push(40 + Math.random() * 120);
    bvx.push((Math.random() - 0.5) * 60);
    bvy.push((Math.random() - 0.5) * 60);
    br.push(5 + Math.floor(Math.random() * 6));
    bc.push(COLORS[bx.length % COLORS.length]);
}

function reset() {
    bx = []; by = []; bvx = []; bvy = []; br = []; bc = [];
    for (var i = 0; i < 8; i++) addBall();
}
reset();

var TOP = 30, BOT = 226;      // playfield bounds (below title, above footer)

function loop() {
    var now = m5stack.millis();
    var dt = (now - last) / 1000;
    last = now;
    if (dt > 0.05) dt = 0.05;

    if (buttons.wasPressed(0)) addBall();
    if (buttons.wasPressed(2)) reset();

    // --- IMU gravity ---
    var ax = 0, ay = 0;
    if (imuOk) {
        try {
            var d = imu.read();
            ax = d.ax * GX;
            ay = d.ay * GY;
        } catch (e) { imuOk = false; }
    }

    // --- physics ---
    var G = 500;   // px/s^2 per g
    for (var i = 0; i < bx.length; i++) {
        bvx[i] += ax * G * dt;
        bvy[i] += ay * G * dt;
        bx[i] += bvx[i] * dt;
        by[i] += bvy[i] * dt;
        var r = br[i];
        if (bx[i] < r)     { bx[i] = r;     bvx[i] = -bvx[i] * 0.82; }
        if (bx[i] > 320-r) { bx[i] = 320-r; bvx[i] = -bvx[i] * 0.82; }
        if (by[i] < TOP+r) { by[i] = TOP+r; bvy[i] = -bvy[i] * 0.82; }
        if (by[i] > BOT-r) { by[i] = BOT-r; bvy[i] = -bvy[i] * 0.82; }
    }
    // ball-ball collisions (equal mass elastic-ish)
    for (var i = 0; i < bx.length; i++) {
        for (var j = i + 1; j < bx.length; j++) {
            var dx = bx[j] - bx[i], dy = by[j] - by[i];
            var dist2 = dx * dx + dy * dy;
            var rsum = br[i] + br[j];
            if (dist2 > 0 && dist2 < rsum * rsum) {
                var dist = Math.sqrt(dist2);
                var nx = dx / dist, ny = dy / dist;
                var overlap = (rsum - dist) / 2;
                bx[i] -= nx * overlap; by[i] -= ny * overlap;
                bx[j] += nx * overlap; by[j] += ny * overlap;
                var dvx = bvx[j] - bvx[i], dvy = bvy[j] - bvy[i];
                var rel = dvx * nx + dvy * ny;
                if (rel < 0) {
                    var imp = rel * 0.9;
                    bvx[i] += imp * nx; bvy[i] += imp * ny;
                    bvx[j] -= imp * nx; bvy[j] -= imp * ny;
                }
            }
        }
    }

    // --- draw ---
    display.clear(0x0000);
    display.setText(10, 6, "Tilt balls (IMU gravity)", 0x07FF);
    display.drawLine(8, 22, 312, 22, 0x07FF);
    for (var i = 0; i < bx.length; i++) {
        display.fillCircle(Math.round(bx[i]), Math.round(by[i]), br[i], bc[i]);
    }
    var axS = ax.toFixed(2), ayS = ay.toFixed(2);
    display.setText(10, 228, "a: " + axS + " " + ayS + " g   n:" + bx.length, 0x7BEF);
    if (!imuOk) display.setText(200, 228, "NO IMU", 0xF800);
    display.flush();
}

m5stack.setLoop(loop);
console.log("balls started — tilt to steer, A: add, C: reset");