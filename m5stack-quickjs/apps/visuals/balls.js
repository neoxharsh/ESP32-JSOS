// balls.js — Bouncing balls steered by IMU gravity + directional NeoPixel impacts
//
// Buttons:  A = add ball (max 24)   C = reset   hold B = menu

import { clamp } from "math";
import { drawHeader, drawFooter, rgb565 } from "ui";
import { createWallImpact } from "led_impact";

var imuOk = false;
try { imuOk = imu.setup(); } catch (e) { imuOk = false; }

var impact = createWallImpact({ brightness: 150, tau: 0.16 });

// Sign tuning if the balls steer the wrong way on your unit:
var GX = 1, GY = -1;

var LEFT = 7, RIGHT = 313, TOP = 27, BOT = 216;
var MIN_IMPACT_V = 22;   // skip LED flash when balls settle quietly against a wall

var MAXB = 24;
var bx = [], by = [], bvx = [], bvy = [], br = [], brgb = [], bc565 = [];
var PALETTE = [
    [255, 45,  45 ],
    [40,  245, 95 ],
    [55,  145, 255],
    [255, 225, 30 ],
    [255, 55,  225],
    [35,  240, 255],
    [255, 145, 25 ],
    [165, 195, 255]
];
var last = m5stack.millis();
var wallFlash = { left: 0, right: 0, top: 0, bottom: 0 };

function addBall() {
    if (bx.length >= MAXB) return;
    var col = PALETTE[bx.length % PALETTE.length];
    bx.push(24 + Math.random() * 272);
    by.push(40 + Math.random() * 120);
    bvx.push((Math.random() - 0.5) * 80);
    bvy.push((Math.random() - 0.5) * 80);
    br.push(5 + Math.floor(Math.random() * 5));
    brgb.push(col);
    bc565.push(rgb565(col[0], col[1], col[2]));
}

function reset() {
    bx = []; by = []; bvx = []; bvy = []; br = []; brgb = []; bc565 = [];
    for (var i = 0; i < 8; i++) addBall();
}
reset();

function strikeWall(wall, normPos, vel, rgb) {
    var mag = Math.abs(vel);
    if (mag < MIN_IMPACT_V) return;
    var s = clamp(mag / 240, 0.28, 1.0);
    impact.hit(wall, normPos, rgb[0], rgb[1], rgb[2], s);
    if (s > wallFlash[wall]) wallFlash[wall] = s;
}

function drawWallMirrors() {
    impact.drawArenaFrame(LEFT, TOP, RIGHT, BOT, 0x2124);
    if (wallFlash.top > 0.15)    display.fillRect(LEFT, TOP, RIGHT - LEFT, 2, 0xFFE0);
    if (wallFlash.bottom > 0.15) display.fillRect(LEFT, BOT - 2, RIGHT - LEFT, 2, 0xFFE0);
    if (wallFlash.left > 0.15)   display.fillRect(LEFT, TOP, 2, BOT - TOP, 0x07FF);
    if (wallFlash.right > 0.15)  display.fillRect(RIGHT - 2, TOP, 2, BOT - TOP, 0x07FF);
}

function loop() {
    var now = m5stack.millis();
    var dt = (now - last) / 1000;
    last = now;
    if (dt <= 0) dt = 0.016;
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

    // --- physics + wall LED impact ---
    var G = 500;
    var wSpan = RIGHT - LEFT;
    var hSpan = BOT - TOP;
    for (var i = 0; i < bx.length; i++) {
        bvx[i] += ax * G * dt;
        bvy[i] += ay * G * dt;
        bx[i] += bvx[i] * dt;
        by[i] += bvy[i] * dt;

        var r = br[i];
        var col = brgb[i];
        if (bx[i] < LEFT + r) {
            bx[i] = LEFT + r;
            strikeWall("left", (by[i] - TOP) / hSpan, bvx[i], col);
            bvx[i] = Math.abs(bvx[i]) * 0.82;
        } else if (bx[i] > RIGHT - r) {
            bx[i] = RIGHT - r;
            strikeWall("right", (by[i] - TOP) / hSpan, bvx[i], col);
            bvx[i] = -Math.abs(bvx[i]) * 0.82;
        }
        if (by[i] < TOP + r) {
            by[i] = TOP + r;
            strikeWall("top", (bx[i] - LEFT) / wSpan, bvy[i], col);
            bvy[i] = Math.abs(bvy[i]) * 0.82;
        } else if (by[i] > BOT - r) {
            by[i] = BOT - r;
            strikeWall("bottom", (bx[i] - LEFT) / wSpan, bvy[i], col);
            bvy[i] = -Math.abs(bvy[i]) * 0.82;
        }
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

    var wf = Math.exp(-dt / 0.14);
    wallFlash.left *= wf;
    wallFlash.right *= wf;
    wallFlash.top *= wf;
    wallFlash.bottom *= wf;
    impact.update(dt);

    // --- draw ---
    display.clear(0x0000);
    var hdrRight = imuOk ? ("n:" + bx.length + " " + ax.toFixed(1) + "," + ay.toFixed(1)) : ("NO IMU  n:" + bx.length);
    drawHeader("TILT BALLS + LED", hdrRight);
    drawWallMirrors();

    for (var i = 0; i < bx.length; i++) {
        display.fillCircle(Math.round(bx[i]), Math.round(by[i]), br[i], bc565[i]);
    }

    drawFooter("A:+Ball (" + bx.length + "/" + MAXB + ")  C:Reset  hold B:Menu");
    display.flush();
}

m5stack.setLoop(loop);
console.log("balls started — IMU gravity + NeoPixel wall impacts");
