// easing_leds.js — NeoPixel animation + curve plot using ES module imports ("math", "ui")
import { easeInOutQuad, lerp, clamp } from "math";
import { drawHeader, drawFooter, drawBar, rgb565 } from "ui";

neopixel.setup(15, 10, 60);
var phase = 0, dir = 1, palIdx = 0;
var COLS = [
    { name: "CYAN",   r: 0,   g: 200, b: 255 },
    { name: "AMBER",  r: 255, g: 140, b: 0   },
    { name: "PURPLE", r: 180, g: 40,  b: 255 },
    { name: "EMERALD",r: 30,  g: 230, b: 110 }
];

m5stack.setLoop(function () {
    if (buttons.wasPressed(buttons.keys.KEY_A)) palIdx = (palIdx + 1) % COLS.length;
    if (buttons.wasPressed(buttons.keys.KEY_C)) dir = -dir;

    phase += 0.025 * dir;
    if (phase >= 1) { phase = 1; dir = -1; }
    if (phase <= 0) { phase = 0; dir = 1; }

    var e = easeInOutQuad(phase);
    var pos = lerp(0, 9, e);
    var col = COLS[palIdx];

    for (var i = 0; i < 10; i++) {
        var d = clamp(1 - Math.abs(i - pos) * 0.45, 0, 1);
        neopixel.setPixel(i, Math.round(col.r * d), Math.round(col.g * d), Math.round(col.b * d));
    }
    neopixel.show();

    display.clear(display.BLACK);
    drawHeader("EASING LED + CURVE", col.name);

    // Draw easeInOutQuad curve
    display.fillRect(20, 36, 280, 120, 0x0841);
    var px = 20, py = 155;
    for (var x = 0; x <= 280; x += 4) {
        var t = x / 280;
        var yv = easeInOutQuad(t);
        var sx = 20 + x, sy = 155 - Math.round(yv * 114);
        display.drawLine(px, py, sx, sy, display.DARKGREY || 0x4208);
        px = sx; py = sy;
    }
    var dotX = 20 + Math.round(phase * 280);
    var dotY = 155 - Math.round(e * 114);
    display.fillCircle(dotX, dotY, 5, rgb565(col.r, col.g, col.b));

    drawBar(20, 174, 280, 18, Math.round(e * 100), rgb565(col.r, col.g, col.b));
    display.setTextSize(1);
    display.setText(20, 200, "t=" + phase.toFixed(2) + "  ease=" + e.toFixed(2) + "  LED=" + pos.toFixed(1), display.WHITE);
    drawFooter("A:Color  C:Reverse  B(hold):Exit");
    display.flush();
});

console.log("easing_leds started");
