// fire.js — fast Doom fire using display.blitIndexed (64x48, 5px cells)
//
// Buttons:  A = wind gust   C = cycle color palette   hold B = menu

var W = 64, H = 48, CW = 5;
var heat = new Uint8Array(W * H);
var rng = 0x13572468 | 0;
var DX = new Int8Array([-1, 0, 0, 0, 1, 0, -1, 1]);
var palIdx = 0;
var topY = H - 2;
var gustTicks = 0;
var lastFpsMs = m5stack.millis();
var fpsFrames = 0;
var fps = 0;

function rgb565(r, g, b) {
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
}

function makePalette(mode) {
    var pal = new Uint16Array(256);
    for (var i = 0; i < 256; i++) {
        var t = i / 255;
        var r = 0, g = 0, b = 0;
        if (mode === 0) {
            r = Math.min(255, (t * 3.0 * 255) | 0);
            g = t > 0.25 ? Math.min(255, ((t - 0.25) * 1.85 * 255) | 0) : 0;
            b = t > 0.72 ? Math.min(255, ((t - 0.72) * 3.2 * 255) | 0) : 0;
        } else if (mode === 1) {
            r = t > 0.65 ? Math.min(255, ((t - 0.65) * 2.6 * 255) | 0) : 0;
            g = t > 0.22 ? Math.min(255, ((t - 0.22) * 1.65 * 255) | 0) : 0;
            b = Math.min(255, (t * 2.8 * 255) | 0);
        } else {
            r = t > 0.70 ? Math.min(255, ((t - 0.70) * 2.8 * 255) | 0) : 0;
            g = Math.min(255, (t * 2.7 * 255) | 0);
            b = t > 0.35 ? Math.min(255, ((t - 0.35) * 1.2 * 255) | 0) : 0;
        }
        pal[i] = rgb565(r, g, b);
    }
    return pal;
}

var PALS = [makePalette(0), makePalette(1), makePalette(2)];
var PAL_NAMES = ["fire", "blue", "jade"];

function seedBase() {
    var bot = (H - 1) * W;
    for (var x = 0; x < W; x++) {
        rng ^= rng << 13; rng ^= rng >>> 17; rng ^= rng << 5;
        heat[bot + x] = 224 + (rng & 31);
    }
}

function stepSim() {
    var startY = topY > 2 ? topY - 1 : 2;
    var newTop = H - 2;
    var baseCool = gustTicks > 0 ? 2 : 3;
    var windBias = gustTicks > 0 ? 1 : 0;
    if (gustTicks > 0) gustTicks--;

    for (var y = startY; y < H - 1; y++) {
        var ro = y * W;
        var rb = ro + W;
        for (var x = 0; x < W; x++) {
            rng ^= rng << 13; rng ^= rng >>> 17; rng ^= rng << 5;
            var sx = x + DX[(rng >>> 3) & 7] - windBias;
            if (sx < 0) sx += W;
            else if (sx >= W) sx -= W;
            var s = heat[rb + sx];
            if (s === 0) {
                heat[ro + x] = 0;
            } else {
                var v = s - (baseCool + (rng & 7));
                if (v > 0) {
                    heat[ro + x] = v;
                    if (y < newTop) newTop = y;
                } else {
                    heat[ro + x] = 0;
                }
            }
        }
    }
    seedBase();
    topY = newTop;
}

function gust() {
    gustTicks = 18;
    for (var k = 0; k < 140; k++) {
        rng ^= rng << 13; rng ^= rng >>> 17; rng ^= rng << 5;
        var x = (rng >>> 8) % W;
        var y = H - 2 - ((rng >>> 16) % 9);
        heat[y * W + x] = 255;
    }
    if (topY > H - 12) topY = H - 12;
}

display.clear(0x0000);
seedBase();

function loop() {
    if (buttons.wasPressed(0)) gust();
    if (buttons.wasPressed(2)) palIdx = (palIdx + 1) % PALS.length;

    stepSim();
    display.blitIndexed(0, 0, W, H, CW, heat, PALS[palIdx]);

    fpsFrames++;
    var now = m5stack.millis();
    if (now - lastFpsMs >= 500) {
        fps = Math.round(fpsFrames * 1000 / (now - lastFpsMs));
        fpsFrames = 0;
        lastFpsMs = now;
    }
    display.setText(4, 2, PAL_NAMES[palIdx] + " " + fps + "fps  A:gust C:col", 0x5AEB);
    display.flush();
}

m5stack.setLoop(loop);
console.log("fire started");
