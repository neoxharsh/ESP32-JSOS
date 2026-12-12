// rgbtest.js — LED color-order diagnostic for the Fire's 10x SK6812 bar
//
// Shows a color LABEL on screen while the bar is filled with the same
// color. If the bar shows a different color than the label, the strip's
// color order differs from the GRB order the driver assumes.
//
// Steps: RED, GREEN, BLUE, WHITE, YELLOW(R+G), CYAN(G+B), MAGENTA(R+B).
// Note what the BAR actually shows for each step (e.g. "label RED but
// bar shows BLUE") and report it — the driver's byte order gets fixed
// from that.
//
// Buttons: A = pause/resume   hold B = menu

neopixel.setup(15, 10, 200);
var NUM = neopixel.count();

var SEQS = [
    { name: "RED",     rgb: [255, 0, 0] },
    { name: "GREEN",   rgb: [0, 255, 0] },
    { name: "BLUE",    rgb: [0, 0, 255] },
    { name: "WHITE",   rgb: [255, 255, 255] },
    { name: "YELLOW",  rgb: [255, 255, 0] },
    { name: "CYAN",    rgb: [0, 255, 255] },
    { name: "MAGENTA", rgb: [255, 0, 255] },
];
var STEP_MS = 1600;
var idx = 0;
var t0 = m5stack.millis();
var paused = false;

function to565(rgb) {
    return ((rgb[0] >> 3) << 11) | ((rgb[1] >> 2) << 5) | (rgb[2] >> 3);
}

function draw(s, note) {
    display.clear(0x0000);
    display.setText(10, 8, "RGB ORDER TEST", 0x07FF);
    display.drawLine(8, 24, 312, 24, 0x07FF);
    display.fillRect(60, 36, 200, 70, to565(s.rgb));   // expected color
    display.setText(70, 116, "SCREEN: " + s.name, 0xFFFF);
    display.setText(10, 146, "BAR shows: ??? (tell me!)", 0xFFE0);
    display.setText(10, 170, note, 0x7BEF);
    display.setText(10, 210, "A: pause   step " + (idx + 1) + "/" + SEQS.length + "   hold B: menu", 0x7BEF);
    display.flush();
}

function loop() {
    var now = m5stack.millis();
    if (buttons.wasPressed(0)) {
        paused = !paused;
        if (!paused) t0 = now;
    }
    if (paused) {
        draw(SEQS[idx], "PAUSED");
        return;
    }
    if (now - t0 > STEP_MS) {
        t0 = now;
        idx = (idx + 1) % SEQS.length;
    }
    var s = SEQS[idx];
    neopixel.fill(s.rgb[0], s.rgb[1], s.rgb[2]);
    neopixel.show();
    draw(s, "watch the physical bar");
}

m5stack.setLoop(loop);
console.log("rgbtest started:", NUM, "LEDs — cycling", SEQS.length, "colors");
