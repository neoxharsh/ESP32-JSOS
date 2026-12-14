// level.js — Digital Bubble Level & Dual-Axis Tilt Inclinometer
// Hardware: SH200Q/MPU6886 IMU + NeoPixels + Speaker
//
// Buttons:
//   A (tap)   = Zero / Tare current angle (saved to /storage/level_cal.json)
//   A (hold)  = Reset to factory raw 0
//   tap B     = toggle level-lock chime (SFX ON/OFF)
//   C         = freeze / hold current reading
//   hold B    = return to menu

var CAL_PATH = "/storage/level_cal.json";
var imuOk = false;
try { imuOk = imu.setup(); } catch (e) { imuOk = false; }
try { neopixel.setup(15, 10, 110); } catch (e) {}

var cal = { ox: 0, oy: 0, ozErr: 0 };
try {
    if (fs.exists(CAL_PATH)) {
        var loaded = JSON.parse(fs.readText(CAL_PATH));
        if (loaded && typeof loaded.ox === "number") cal = loaded;
    }
} catch (e) {}

var fx = 0, fy = 0, fz = 1;
var hasSample = false;
var frozen = false;
var sfxOn = true;
var wasLevel = false;
var flashMsg = "";
var flashUntil = 0;
var aDownAt = -1;
var aHandledHold = false;
var bDownAt = -1;

function saveCal() {
    try { fs.writeText(CAL_PATH, JSON.stringify(cal)); } catch (e) {}
}

function fmt1(v) {
    var sign = v < 0 ? "-" : "+";
    var a = Math.abs(v);
    var t = Math.round(a * 10);
    var w = Math.floor(t / 10);
    var f = t % 10;
    return sign + w + "." + f;
}

function fmtAbs1(v) {
    var t = Math.round(Math.abs(v) * 10);
    return Math.floor(t / 10) + "." + (t % 10);
}

function clamp(v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); }

function cleanup() {
    try { audio.stop(); } catch (e) {}
    try { neopixel.off(); } catch (e) {}
}

function updateLeds(rollDeg, pitchDeg, totalDeg) {
    var i;
    if (totalDeg <= 0.5) {
        for (i = 0; i < 5; i++) {
            var green = (i >= 1 && i <= 3) ? 140 : 40;
            neopixel.setPixel(i, 0, green, 25);
            neopixel.setPixel(9 - i, 0, green, 25);
        }
        neopixel.show();
        return;
    }
    var mag = clamp(Math.round((totalDeg / 15) * 5), 1, 5);
    var r = totalDeg > 8 ? 220 : 200;
    var g = totalDeg > 8 ? 35 : 130;
    for (i = 0; i < 5; i++) {
        var onR = (rollDeg >= -0.8) && (i < mag);
        var onL = (rollDeg <= 0.8)  && (i < mag);
        neopixel.setPixel(4 - i, onR ? r : 0, onR ? g : 0, 0);
        neopixel.setPixel(5 + i, onL ? r : 0, onL ? g : 0, 0);
    }
    neopixel.show();
}

function loop() {
    var now = m5stack.millis();

    // Button A: tap = tare & save, hold >= 0.8s = reset factory raw
    if (buttons.isPressed(0)) {
        if (aDownAt < 0) {
            aDownAt = now;
            aHandledHold = false;
        } else if (!aHandledHold && now - aDownAt >= 800 && imuOk) {
            aHandledHold = true;
            cal = { ox: 0, oy: 0, ozErr: 0 };
            try { if (fs.exists(CAL_PATH)) fs.remove(CAL_PATH); } catch (e) {}
            flashMsg = "FACTORY 0";
            flashUntil = now + 1200;
        }
    } else if (aDownAt >= 0) {
        if (!aHandledHold && imuOk) {
            // Average 6 samples quickly for clean zero
            var sx = 0, sy = 0, sz = 0;
            for (var k = 0; k < 6; k++) {
                var rr = imu.read();
                sx += rr.ax; sy += rr.ay; sz += rr.az;
            }
            cal.ox = sx / 6;
            cal.oy = sy / 6;
            var azAvg = sz / 6;
            cal.ozErr = azAvg >= 0 ? (azAvg - 1.0) : (azAvg + 1.0);
            saveCal();
            fx = 0; fy = 0; fz = azAvg >= 0 ? 1 : -1;
            flashMsg = "ZERO SAVED";
            flashUntil = now + 1200;
        }
        aDownAt = -1;
    }

    if (buttons.wasPressed(2)) {
        frozen = !frozen;
    }

    if (buttons.isPressed(1)) {
        if (bDownAt < 0) bDownAt = now;
        else if (now - bDownAt >= 850) cleanup();
    } else if (bDownAt >= 0) {
        if (now - bDownAt < 600) sfxOn = !sfxOn;
        bDownAt = -1;
    }

    display.clear(0x0000);
    display.fillRect(0, 0, 320, 24, 0x0841);
    display.setTextSize(1);
    display.setText(8, 7, "BUBBLE LEVEL", 0x07FF);
    display.setText(118, 7, sfxOn ? "SFX:ON" : "SFX:OFF", sfxOn ? 0x07E0 : 0x7BEF);
    if (frozen) {
        display.fillRect(190, 4, 48, 16, 0xF800);
        display.setText(196, 7, "HOLD", 0xFFFF);
    } else if (now < flashUntil) {
        display.fillRect(190, 4, 80, 16, 0x03E0);
        display.setText(196, 7, flashMsg, 0xFFFF);
    }
    display.drawLine(0, 24, 319, 24, 0x2945);

    if (!imuOk) {
        display.setText(16, 90, "IMU not detected!", 0xF800);
        display.setText(16, 110, "Check SH200Q/MPU6886 on I2C", 0x7BEF);
        display.flush();
        return;
    }

    if (!frozen) {
        var d = imu.read();
        var ax = d.ax - cal.ox;
        var ay = d.ay - cal.oy;
        var az = d.az - cal.ozErr;
        if (!hasSample) {
            fx = ax; fy = ay; fz = az;
            hasSample = true;
        } else {
            fx = fx * 0.78 + ax * 0.22;
            fy = fy * 0.78 + ay * 0.22;
            fz = fz * 0.78 + az * 0.22;
        }
    }

    var rollDeg  = Math.atan2(fx, Math.sqrt(fy * fy + fz * fz)) * 180 / Math.PI;
    var pitchDeg = Math.atan2(fy, Math.sqrt(fx * fx + fz * fz)) * 180 / Math.PI;
    var totalDeg = Math.atan2(Math.sqrt(fx * fx + fy * fy), Math.abs(fz)) * 180 / Math.PI;
    var isLevel = totalDeg <= 0.5;

    if (!frozen && isLevel && !wasLevel && sfxOn) {
        try { audio.tone(1320, 45); } catch (e) {}
    }
    wasLevel = isLevel;
    updateLeds(rollDeg, pitchDeg, totalDeg);

    // 1. Horizontal X-axis tube vial (top)
    var hx = 44, hy = 31, hw = 236, hh = 18;
    display.fillRect(hx, hy, hw, hh, 0x0220);
    display.drawLine(hx, hy, hx + hw, hy, 0x07E0);
    display.drawLine(hx, hy + hh, hx + hw, hy + hh, 0x07E0);
    var hMid = hx + (hw >> 1);
    display.drawLine(hMid - 12, hy, hMid - 12, hy + hh, 0x7BEF);
    display.drawLine(hMid + 12, hy, hMid + 12, hy + hh, 0x7BEF);
    // Bubble floats uphill (+ax => +rollDeg moves right)
    var hOff = clamp(Math.round((rollDeg / 25) * (hw / 2 - 14)), -(hw / 2 - 14), hw / 2 - 14);
    var hbCol = Math.abs(rollDeg) <= 0.5 ? 0x07E0 : 0x07FF;
    display.fillCircle(hMid + hOff, hy + (hh >> 1), 7, hbCol);
    display.fillCircle(hMid + hOff - 2, hy + (hh >> 1) - 2, 2, 0xFFFF);

    // 2. Vertical Y-axis tube vial (left)
    var vx = 10, vy = 56, vw = 18, vh = 152;
    display.fillRect(vx, vy, vw, vh, 0x0220);
    display.drawLine(vx, vy, vx, vy + vh, 0x07E0);
    display.drawLine(vx + vw, vy, vx + vw, vy + vh, 0x07E0);
    var vMid = vy + (vh >> 1);
    display.drawLine(vx, vMid - 10, vx + vw, vMid - 10, 0x7BEF);
    display.drawLine(vx, vMid + 10, vx + vw, vMid + 10, 0x7BEF);
    // Bubble floats uphill (-ay => -pitchDeg moves up)
    var vOff = clamp(Math.round((-pitchDeg / 25) * (vh / 2 - 12)), -(vh / 2 - 12), vh / 2 - 12);
    var vbCol = Math.abs(pitchDeg) <= 0.5 ? 0x07E0 : 0x07FF;
    display.fillCircle(vx + (vw >> 1), vMid + vOff, 7, vbCol);
    display.fillCircle(vx + (vw >> 1) - 2, vMid + vOff - 2, 2, 0xFFFF);

    // 3. Center 2D Bullseye Vial
    var cx = 122, cy = 134, cr = 68;
    display.fillCircle(cx, cy, cr, isLevel ? 0x0180 : 0x0102);
    display.drawCircle(cx, cy, cr, isLevel ? 0x07E0 : 0x39E7);
    display.drawCircle(cx, cy, 44, 0x2104);
    display.drawCircle(cx, cy, 20, isLevel ? 0x07E0 : 0x4208);
    display.drawLine(cx - cr, cy, cx + cr, cy, 0x2104);
    display.drawLine(cx, cy - cr, cx, cy + cr, 0x2104);

    // Non-linear scale makes small angles (0..5 deg) roomy and responsive!
    var maxDeg = 20;
    var bxRaw = clamp(rollDeg / maxDeg, -1, 1);
    var byRaw = clamp(-pitchDeg / maxDeg, -1, 1);
    var bDist = Math.sqrt(bxRaw * bxRaw + byRaw * byRaw);
    if (bDist > 1) { bxRaw /= bDist; byRaw /= bDist; }
    // Subtle curve (sign * sqrt) gives high precision near center
    var bx = cx + Math.round(bxRaw * (cr - 14));
    var by = cy + Math.round(byRaw * (cr - 14));

    var bCol = isLevel ? 0x07E0 : (totalDeg < 3.0 ? 0xFFE0 : 0x07FF);
    display.fillCircle(bx, by, 13, bCol);
    display.drawCircle(bx, by, 13, 0xFFFF);
    display.fillCircle(bx - 4, by - 4, 3, 0xFFFF);

    // 4. Readout Card (right side)
    var rx = 204;
    display.fillRect(rx, 58, 108, 150, 0x0841);
    display.drawLine(rx, 58, rx + 108, 58, 0x2945);
    display.drawLine(rx, 208, rx + 108, 208, 0x2945);

    display.setText(rx + 8, 66, "TOTAL TILT", 0x7BEF);
    display.setTextSize(2);
    var tiltCol = isLevel ? 0x07E0 : (totalDeg < 3.0 ? 0xFFE0 : 0xFFFF);
    display.setText(rx + 8, 82, fmtAbs1(totalDeg) + "deg", tiltCol);
    display.setTextSize(1);

    if (isLevel) {
        display.fillRect(rx + 8, 106, 92, 16, 0x03E0);
        display.setText(rx + 32, 110, "LEVEL!", 0xFFFF);
    } else {
        display.setText(rx + 8, 108, totalDeg > 45 ? "VERTICAL" : "TILTING", 0xFD20);
    }

    display.setText(rx + 8, 132, "ROLL (X):", 0x7BEF);
    display.setText(rx + 8, 145, fmt1(rollDeg) + " deg", 0x07FF);
    display.setText(rx + 8, 166, "PITCH (Y):", 0x7BEF);
    display.setText(rx + 8, 179, fmt1(pitchDeg) + " deg", 0xFFE0);

    display.setText(10, 224, "A:Zero(hold=Raw) B:Sfx C:Hold holdB:Menu", 0x39E7);
    display.flush();
}

m5stack.setLoop(loop);
console.log("bubble level started");
