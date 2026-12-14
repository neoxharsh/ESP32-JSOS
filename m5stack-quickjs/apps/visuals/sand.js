// sand.js — Two-Phase Sand + Water + Magnetic Iron Simulator (320x240 Full-Screen)
//
// Buttons:
//   A (tap / hold) = pour Sand (sinks & displaces water, darkens when soaked)
//   C (tap / hold) = pour Water (levels out, seeps into air pockets & saturates sand)
//   B (tap < 0.5s) = reset scene & tare magnetometer   |   B (hold 1s) = menu

try { imu.setup(); } catch (e) {}
try { mag.setup(); } catch (e) {}
try { neopixel.setup(15, 10, 145); } catch (e) {}

var seed = 0x13572468;
try {
    var rb = crypto.randomBytes(4);
    seed = ((rb[0] << 24) | (rb[1] << 16) | (rb[2] << 8) | rb[3]) >>> 0;
} catch (e) {}

var sand = loadNative("lib/sand.elf");
sand.init(seed, 720, 0);
display.clear(0x0000);

var lastMs = m5stack.millis();
var toastUntil = lastMs + 2800;
var toastCleared = false;
var toastText = "A:Sand  C:Water  B:Reset  hold B:Menu";
var fpsAvg = 0;
var bDownAt = -1;

function showToast(msg, ms) {
    toastText = msg;
    toastUntil = m5stack.millis() + (ms || 1400);
    toastCleared = false;
}

function pourPoint() {
    // Pour from the "top" relative to current gravity so tilting/flipping always pours down
    var gx = sand.stat(0) / 1000;
    var gy = sand.stat(1) / 1000;
    var px = Math.round(32 - gx * 20);
    var py = Math.round(24 - gy * 16);
    if (px < 8)  px = 8;  if (px > 55) px = 55;
    if (py < 4)  py = 4;  if (py > 43) py = 43;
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
        sand.pour(pt[0], pt[1], 36, 0);
        showToast("Sand (" + sand.stat(6) + "/1250)", 1100);
    } else if (buttons.isPressed(0)) {
        var pt2 = pourPoint();
        sand.pour(pt2[0], pt2[1], 12, 0);
    }

    if (buttons.wasPressed(2)) {
        var pt3 = pourPoint();
        sand.pour(pt3[0], pt3[1], 40, 2);
        showToast("Water (" + sand.stat(6) + "/1250)", 1100);
    } else if (buttons.isPressed(2)) {
        var pt4 = pourPoint();
        sand.pour(pt4[0], pt4[1], 14, 2);
    }

    // Short tap B (<500ms) resets pile + tares magnet; holding B >=1s is handled by OS menu
    if (buttons.wasPressed(1)) bDownAt = now;
    if (buttons.wasReleased(1)) {
        if (bDownAt >= 0 && (now - bDownAt) < 500) {
            sand.init(seed, 720, 0);
            sand.calibrate();
            showToast("Reset + Tare", 1200);
        }
        bDownAt = -1;
    }

    if (!toastCleared && now >= toastUntil) {
        sand.redraw();
        toastCleared = true;
    }

    sand.step();

    if (!toastCleared) {
        var msg = toastText + " (" + fpsAvg.toFixed(0) + "f)";
        display.setTextSize(1);
        display.fillRect(4, 4, msg.length * 6 + 8, 12, 0x1084);
        display.setText(8, 6, msg, 0xFFE0);
        display.flushRect(4, 4, msg.length * 6 + 8, 12);
    }
}

m5stack.setLoop(loop);
console.log("sand+water started (A:sand C:water tapB:reset)");
