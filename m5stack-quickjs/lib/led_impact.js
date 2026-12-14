// /storage/lib/led_impact.js — Directional NeoPixel wall-impact & decay fade helper
//
// M5Stack Fire M5GO base SK6812 bar layout (GPIO15, 10 LEDs):
//   - Right bar: indices 0..4
//   - Left  bar: indices 5..9
// Default top-to-bottom order matches the clockwise U-chain around the base;
// pass { flipped: true } or call toggleFlip() to reverse top/bottom mapping.

import { clamp } from "math";

var RIGHT_NORMAL = [0, 1, 2, 3, 4];
var LEFT_NORMAL  = [9, 8, 7, 6, 5];
var RIGHT_FLIP   = [4, 3, 2, 1, 0];
var LEFT_FLIP    = [5, 6, 7, 8, 9];

export function createWallImpact(opts) {
    var cfg = opts || {};
    var gpio = cfg.gpio !== undefined ? cfg.gpio : 15;
    var count = cfg.count !== undefined ? cfg.count : 10;
    var brightness = cfg.brightness !== undefined ? cfg.brightness : 140;
    var tau = cfg.tau !== undefined ? cfg.tau : 0.18;
    var flipped = !!cfg.flipped;

    var npOk = false;
    try {
        neopixel.setup(gpio, count, brightness);
        neopixel.clear();
        neopixel.show();
        npOk = true;
    } catch (e) {
        npOk = false;
    }

    // Floating-point RGB accumulator per LED (3 channels * 10 LEDs)
    var buf = [];
    for (var i = 0; i < count * 3; i++) buf.push(0);

    function rightMap() { return flipped ? RIGHT_FLIP : RIGHT_NORMAL; }
    function leftMap()  { return flipped ? LEFT_FLIP  : LEFT_NORMAL;  }

    function addLed(idx, w, r, g, b) {
        if (idx < 0 || idx >= count || w <= 0) return;
        var base = idx * 3;
        var nr = buf[base]     + r * w;
        var ng = buf[base + 1] + g * w;
        var nb = buf[base + 2] + b * w;
        buf[base]     = nr > 255 ? 255 : nr;
        buf[base + 1] = ng > 255 ? 255 : ng;
        buf[base + 2] = nb > 255 ? 255 : nb;
    }

    function hitSide(map, normY, strength, r, g, b) {
        var pos = clamp(normY, 0, 1) * 4;
        for (var k = 0; k < 5; k++) {
            var w = 1 - Math.abs(k - pos) * 0.65;
            if (w > 0) addLed(map[k], w * strength, r, g, b);
        }
    }

    function hitCap(isTop, normX, strength, r, g, b) {
        var x = clamp(normX, 0, 1);
        var wl = clamp(1.15 - x * 1.15, 0.15, 1.0) * strength;
        var wr = clamp(x * 1.15,        0.15, 1.0) * strength;
        var L = leftMap(), R = rightMap();
        var i0 = isTop ? 0 : 4;
        var i1 = isTop ? 1 : 3;
        addLed(L[i0], wl,        r, g, b);
        addLed(L[i1], wl * 0.35, r, g, b);
        addLed(R[i0], wr,        r, g, b);
        addLed(R[i1], wr * 0.35, r, g, b);
    }

    return {
        isReady: function () { return npOk; },
        isFlipped: function () { return flipped; },

        toggleFlip: function () {
            flipped = !flipped;
            return flipped;
        },

        // wall: "left" | "right" | "top" | "bottom"
        // normPos: 0..1 along that wall (top->bottom for left/right, left->right for top/bottom)
        hit: function (wall, normPos, r, g, b, strength) {
            var s = clamp(strength !== undefined ? strength : 1.0, 0.1, 1.0);
            if (wall === "right") {
                hitSide(rightMap(), normPos, s, r, g, b);
            } else if (wall === "left") {
                hitSide(leftMap(), normPos, s, r, g, b);
            } else if (wall === "top") {
                hitCap(true, normPos, s, r, g, b);
            } else if (wall === "bottom") {
                hitCap(false, normPos, s, r, g, b);
            }
        },

        // Exponential decay + NeoPixel TX
        update: function (dt) {
            var cdt = clamp(dt || 0.016, 0.001, 0.1);
            var decay = Math.exp(-cdt / tau);
            for (var i = 0; i < count; i++) {
                var base = i * 3;
                var rr = buf[base]     * decay;
                var gg = buf[base + 1] * decay;
                var bb = buf[base + 2] * decay;
                buf[base]     = rr < 1.0 ? 0 : rr;
                buf[base + 1] = gg < 1.0 ? 0 : gg;
                buf[base + 2] = bb < 1.0 ? 0 : bb;
                if (npOk) {
                    neopixel.setPixel(i, Math.round(buf[base]), Math.round(buf[base + 1]), Math.round(buf[base + 2]));
                }
            }
            if (npOk) neopixel.show();
        },

        // 565 color of slot k (0=top .. 4=bottom) on "left" or "right" side bar for on-screen mirror
        sideColor565: function (side, k) {
            var idx = (side === "left" ? leftMap() : rightMap())[k];
            var base = idx * 3;
            var rr = Math.round(buf[base]);
            var gg = Math.round(buf[base + 1]);
            var bb = Math.round(buf[base + 2]);
            return ((rr & 0xF8) << 8) | ((gg & 0xFC) << 3) | ((bb & 0xF8) >> 3);
        },

        // Draw 5-segment left/right NeoPixel mirror pips and a 1px arena outline
        drawArenaFrame: function (left, top, right, bot, borderCol) {
            var segH = Math.floor((bot - top - 8) / 5);
            for (var k = 0; k < 5; k++) {
                var sy = top + 4 + k * segH;
                var lc = this.sideColor565("left", k);
                var rc = this.sideColor565("right", k);
                display.fillRect(1, sy, 4, segH - 3, lc || 0x1082);
                display.fillRect(315, sy, 4, segH - 3, rc || 0x1082);
            }
            var bc = borderCol !== undefined ? borderCol : 0x2124;
            display.drawLine(left, top, right, top, bc);
            display.drawLine(left, bot, right, bot, bc);
            display.drawLine(left, top, left, bot, bc);
            display.drawLine(right, top, right, bot, bc);
        },

        clear: function () {
            for (var i = 0; i < count * 3; i++) buf[i] = 0;
            if (npOk) {
                neopixel.clear();
                neopixel.show();
            }
        }
    };
}
