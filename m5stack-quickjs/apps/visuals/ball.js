// ball.js — Bouncing Ball with Directional NeoPixel Wall Impact & Decay Fade
//
// Buttons:  A = cycle speed   C = flip LED top/bot   hold B = menu

import { clamp } from "math";
import { drawHeader, drawFooter, rgb565 } from "ui";
import { createWallImpact } from "led_impact";

var impact = createWallImpact({ brightness: 150, tau: 0.20 });

var LEFT = 8, RIGHT = 312, TOP = 27, BOT = 216;
var R = 9;

var COLORS = [
    [255, 40,  40 ],   // Red
    [40,  255, 90 ],   // Green
    [50,  140, 255],   // Blue
    [255, 220, 30 ],   // Yellow
    [255, 50,  220],   // Magenta
    [30,  240, 255],   // Cyan
    [255, 140, 20 ]    // Orange
];

var SPEEDS = [1.0, 1.5, 2.2, 3.0];
var spdIdx = 0;

var x = 160, y = 120;
var vx = 165, vy = 115;
var ci = 0;
var bounces = 0;
var lastMs = m5stack.millis();

// Per-wall screen glow state ({ life: 0..1, pos: pixel coord, color: 565 })
var glow = {
    left:   { life: 0, pos: 120, c: 0x07FF },
    right:  { life: 0, pos: 120, c: 0x07FF },
    top:    { life: 0, pos: 160, c: 0x07FF },
    bottom: { life: 0, pos: 160, c: 0x07FF }
};

function currentColor565() {
    var c = COLORS[ci];
    return rgb565(c[0], c[1], c[2]);
}

function nextColor() {
    ci = (ci + 1) % COLORS.length;
    return COLORS[ci];
}

function triggerHit(wall, normPos, screenPos) {
    var c = nextColor();
    var c565 = rgb565(c[0], c[1], c[2]);
    bounces++;
    impact.hit(wall, normPos, c[0], c[1], c[2], 1.0);
    glow[wall].life = 1.0;
    glow[wall].pos = screenPos;
    glow[wall].c = c565;
}

function drawArena() {
    impact.drawArenaFrame(LEFT, TOP, RIGHT, BOT, 0x2124);

    if (glow.top.life > 0.05) {
        var tx = clamp(Math.round(glow.top.pos) - 24, LEFT, RIGHT - 48);
        display.fillRect(tx, TOP, 48, 3, glow.top.c);
    }
    if (glow.bottom.life > 0.05) {
        var bx = clamp(Math.round(glow.bottom.pos) - 24, LEFT, RIGHT - 48);
        display.fillRect(bx, BOT - 3, 48, 3, glow.bottom.c);
    }
    if (glow.left.life > 0.05) {
        var ly = clamp(Math.round(glow.left.pos) - 20, TOP, BOT - 40);
        display.fillRect(LEFT, ly, 3, 40, glow.left.c);
    }
    if (glow.right.life > 0.05) {
        var ry = clamp(Math.round(glow.right.pos) - 20, TOP, BOT - 40);
        display.fillRect(RIGHT - 3, ry, 3, 40, glow.right.c);
    }
}

function loop() {
    var now = m5stack.millis();
    var dt = (now - lastMs) / 1000;
    lastMs = now;
    if (dt <= 0) dt = 0.016;
    if (dt > 0.05) dt = 0.05;

    if (buttons.wasPressed(0)) spdIdx = (spdIdx + 1) % SPEEDS.length;
    if (buttons.wasPressed(2)) impact.toggleFlip();

    var mult = SPEEDS[spdIdx];
    x += vx * mult * dt;
    y += vy * mult * dt;

    var spanX = (RIGHT - R) - (LEFT + R);
    var spanY = (BOT - R) - (TOP + R);

    if (x <= LEFT + R) {
        x = LEFT + R;
        vx = Math.abs(vx);
        triggerHit("left", (y - (TOP + R)) / spanY, y);
    } else if (x >= RIGHT - R) {
        x = RIGHT - R;
        vx = -Math.abs(vx);
        triggerHit("right", (y - (TOP + R)) / spanY, y);
    }

    if (y <= TOP + R) {
        y = TOP + R;
        vy = Math.abs(vy);
        triggerHit("top", (x - (LEFT + R)) / spanX, x);
    } else if (y >= BOT - R) {
        y = BOT - R;
        vy = -Math.abs(vy);
        triggerHit("bottom", (x - (LEFT + R)) / spanX, x);
    }

    var gfade = Math.exp(-dt / 0.16);
    glow.left.life *= gfade;
    glow.right.life *= gfade;
    glow.top.life *= gfade;
    glow.bottom.life *= gfade;

    impact.update(dt);

    display.clear(0x0000);
    drawHeader("BOUNCING BALL + LED", mult.toFixed(1) + "x  #" + bounces);
    drawArena();

    var bx = Math.round(x), by = Math.round(y);
    display.fillCircle(bx, by, R, currentColor565());
    display.fillCircle(bx - 3, by - 3, 2, 0xFFFF);

    drawFooter("A:Speed  C:" + (impact.isFlipped() ? "FlipLED*" : "FlipLED") + "  hold B:Menu");
    display.flush();
}

m5stack.setLoop(loop);
console.log("ball started — NeoPixel directional wall impact");
