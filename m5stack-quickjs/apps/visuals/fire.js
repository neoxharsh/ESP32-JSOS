// fire.js — fast Doom-style fire simulation (80x60, 4px cells)
//
// Buttons:  A = wind gust   C = cycle color palette   hold B = menu
//
// Optimizations vs the naive loop:
//   - Inline xorshift32 PRNG + integer arithmetic (0 Math.random / float ops in hot loop)
//   - Dynamic topY tracking skips empty black sky rows
//   - Dirty-checked horizontal RLE spans coalesce adjacent identical cells into
//     single display.fillRect calls without full-screen display.clear() per frame

var W = 80, H = 60, CW = 4;
var heat = new Uint8Array(W * H);
var shown = new Int8Array(W * H);
shown.fill(-1);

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
    var pal = new Uint16Array(32);
    for (var i = 0; i < 32; i++) {
        var t = i / 31;
        var r = 0, g = 0, b = 0;
        if (mode === 0) { // classic orange/gold fire
            r = Math.min(255, (t * 3.0 * 255) | 0);
            g = t > 0.25 ? Math.min(255, ((t - 0.25) * 1.85 * 255) | 0) : 0;
            b = t > 0.72 ? Math.min(255, ((t - 0.72) * 3.2 * 255) | 0) : 0;
        } else if (mode === 1) { // blue plasma flame
            r = t > 0.65 ? Math.min(255, ((t - 0.65) * 2.6 * 255) | 0) : 0;
            g = t > 0.22 ? Math.min(255, ((t - 0.22) * 1.65 * 255) | 0) : 0;
            b = Math.min(255, (t * 2.8 * 255) | 0);
        } else { // emerald wildfire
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
    var startY = topY > 3 ? topY - 1 : 3;
    var newTop = H - 2;
    var baseCool = gustTicks > 0 ? 1 : 2;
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
    return startY;
}

function gust() {
    gustTicks = 18;
    for (var k = 0; k < 180; k++) {
        rng ^= rng << 13; rng ^= rng >>> 17; rng ^= rng << 5;
        var x = (rng >>> 8) % W;
        var y = H - 2 - ((rng >>> 16) % 10);
        heat[y * W + x] = 255;
    }
    if (topY > H - 14) topY = H - 14;
}

function drawDirty(startY) {
    var pal = PALS[palIdx];
    for (var y = startY; y < H; y++) {
        var ro = y * W;
        var py = y * CW;
        var x = 0;
        while (x < W) {
            var c = heat[ro + x] >> 3;
            if (shown[ro + x] === c) {
                x++;
                continue;
            }
            var runStart = x;
            shown[ro + x] = c;
            x++;
            while (x < W) {
                var cn = heat[ro + x] >> 3;
                if (cn !== c) break;
                shown[ro + x] = c;
                x++;
            }
            display.fillRect(runStart * CW, py, (x - runStart) * CW, CW, pal[c]);
        }
    }
}

display.clear(0x0000);
seedBase();

function loop() {
    if (buttons.wasPressed(0)) gust();
    if (buttons.wasPressed(2)) {
        palIdx = (palIdx + 1) % PALS.length;
        shown.fill(-1);
    }

    var startY = stepSim();
    drawDirty(startY);

    fpsFrames++;
    var now = m5stack.millis();
    if (now - lastFpsMs >= 500) {
        fps = Math.round(fpsFrames * 1000 / (now - lastFpsMs));
        fpsFrames = 0;
        lastFpsMs = now;
    }
    display.fillRect(0, 0, 210, 12, 0x0000);
    display.setText(4, 2, PAL_NAMES[palIdx] + " " + fps + "fps  A:gust C:col", 0x5AEB);
    display.flush();
}

m5stack.setLoop(loop);
console.log("fire started");