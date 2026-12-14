// fluid.js — Real-Time Free-Surface 2D SPH Fluid Simulator (320x240 Full-Screen)
//
// Buttons:
//   A (tap / hold) = pour liquid (up to 440 SPH particles)
//   C (tap)        = cycle fluid type (Water / Lava / Bio / Mercury)
//   B (tap < 0.5s) = reset tank & tare magnet   |   B (hold 1s) = menu

try { imu.setup(); } catch (e) {}
try { mag.setup(); } catch (e) {}
try { neopixel.setup(15, 10, 145); } catch (e) {}

var seed = 0x51F7D913;
try {
    var rb = crypto.randomBytes(4);
    seed = ((rb[0] << 24) | (rb[1] << 16) | (rb[2] << 8) | rb[3]) >>> 0;
} catch (e) {}

var fluid = loadNative("lib/fluid.elf");
var MODES = ["Water", "Lava", "Plasma", "Mercury"];
var modeIdx = 0;

fluid.init(seed, 260, modeIdx);
display.clear(0x0000);

var lastMs = m5stack.millis();
var toastUntil = lastMs + 2600;
var toastCleared = false;
var toastText = "A:Pour  C:Mode  B:Reset  hold B:Menu";
var fpsAvg = 0;
var bDownAt = -1;

function showToast(msg, ms) {
    toastText = msg;
    toastUntil = m5stack.millis() + (ms || 1400);
    toastCleared = false;
}

function pourPoint() {
    var gx = fluid.stat(0) / 1000;
    var gy = fluid.stat(1) / 1000;
    var px = Math.round(40 - gx * 26);
    var py = Math.round(30 - gy * 20);
    if (px < 8)  px = 8;  if (px > 71) px = 71;
    if (py < 5)  py = 5;  if (py > 54) py = 54;
    return [px, py];
}

function loop() {
    var now = m5stack.millis();
    var dt = now - lastMs;
    lastMs = now;
    if (dt > 0) {
        var inst = 1000 / dt;
        fpsAvg = fpsAvg ? (fpsAvg * 0.85 + inst * 0.15) : inst;
    }

    if (buttons.wasPressed(0)) {
        var pt = pourPoint();
        fluid.pour(pt[0], pt[1], 24);
        showToast("Pour (" + fluid.stat(6) + "/440)", 1100);
    } else if (buttons.isPressed(0)) {
        var pt2 = pourPoint();
        fluid.pour(pt2[0], pt2[1], 8);
    }

    if (buttons.wasPressed(2)) {
        modeIdx = fluid.mode((modeIdx + 1) % MODES.length);
        showToast(MODES[modeIdx] + "  " + fpsAvg.toFixed(0) + "fps", 1400);
    }

    if (buttons.wasPressed(1)) bDownAt = now;
    if (buttons.wasReleased(1)) {
        if (bDownAt >= 0 && (now - bDownAt) < 500) {
            fluid.init(seed, 260, modeIdx);
            fluid.calibrate();
            showToast("Reset + Tare", 1200);
        }
        bDownAt = -1;
    }

    if (!toastCleared && now >= toastUntil) {
        fluid.redraw();
        toastCleared = true;
    }

    fluid.step();

    if (!toastCleared) {
        var msg = toastText + " (" + fpsAvg.toFixed(0) + "f)";
        display.setTextSize(1);
        display.fillRect(4, 4, msg.length * 6 + 8, 12, 0x1084);
        display.setText(8, 6, msg, 0x07FF);
        display.flushRect(4, 4, msg.length * 6 + 8, 12);
    }
}

m5stack.setLoop(loop);
console.log("fluid started (SPH 80x60 metaball + NeoPixels)");
