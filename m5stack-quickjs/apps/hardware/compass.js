// compass.js — Tilt-Compensated BMM150 Compass + Magnet / Metal Detector
// Hardware: BMM150 (@0x10) + SH200Q IMU (tilt comp) + NeoPixels + Speaker
//
// Modes (C toggles):
//   1. COMPASS: Calibrated 360-deg compass dial + North NeoPixel lock
//   2. DETECT : Relative magnet / ferrous metal detector + uT graph + Geiger tone
//
// Buttons:
//   A       = COMPASS: start/finish 8s Spin Calibration (saved to /storage/mag_cal.json)
//             DETECT : zero ambient baseline (B0)
//   tap B   = DETECT: toggle Geiger audio   |  COMPASS: toggle tilt comp
//   C       = switch COMPASS / DETECT mode
//   hold B  = return to menu

var CAL_PATH = "/storage/mag_cal.json";
var magOk = false;
var imuOk = false;
try { magOk = mag.setup(); } catch (e) { magOk = false; }
try { imuOk = imu.setup(); } catch (e) { imuOk = false; }
try { neopixel.setup(15, 10, 120); } catch (e) {}

var bootMs = m5stack.millis();
var mode = 0; // 0 = compass, 1 = magnet/metal detector
var tiltComp = imuOk;
var audioOn = false;

var cal = {
    calibrated: false,
    minX: -120, maxX: 120,
    minY: -120, maxY: 120,
    minZ: -120, maxZ: 120,
    ox: 0, oy: 0, oz: 0,
    sx: 1, sy: 1, sz: 1
};

function recomputeCal() {
    cal.ox = (cal.minX + cal.maxX) * 0.5;
    cal.oy = (cal.minY + cal.maxY) * 0.5;
    cal.oz = (cal.minZ + cal.maxZ) * 0.5;
    var rx = Math.max(10, (cal.maxX - cal.minX) * 0.5);
    var ry = Math.max(10, (cal.maxY - cal.minY) * 0.5);
    var rz = Math.max(10, (cal.maxZ - cal.minZ) * 0.5);
    var avg = (rx + ry + rz) / 3;
    cal.sx = avg / rx;
    cal.sy = avg / ry;
    cal.sz = avg / rz;
}

try {
    if (fs.exists(CAL_PATH)) {
        var loaded = JSON.parse(fs.readText(CAL_PATH));
        if (loaded && typeof loaded.minX === "number") {
            cal = loaded;
            recomputeCal();
        }
    }
} catch (e) {}

// Calibration state
var calibrating = false;
var calStart = 0;
var calDuration = 8000;
var calMin = null;
var calMax = null;

// Compass smooth filter (circular cos/sin)
var filtCos = 1, filtSin = 0;
var fax = 0, fay = 0, faz = 1;

// Magnet detector state
var baseB = null; // ambient {x, y, z}
var hist = [];
var MAX_HIST = 84;
var peakDeltaUt = 0;
var lastBeepAt = 0;
var bDownAt = -1;

var DIRS = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"];
function cardinal(deg) {
    return DIRS[Math.round(((deg % 360) + 360) % 360 / 45) % 8];
}

function clamp(v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); }

function cleanup() {
    try { audio.stop(); } catch (e) {}
    try { neopixel.off(); } catch (e) {}
}

function startCalibration(now) {
    calibrating = true;
    calStart = now;
    var m = mag.read();
    calMin = { x: m.x, y: m.y, z: m.z };
    calMax = { x: m.x, y: m.y, z: m.z };
}

function finishCalibration() {
    calibrating = false;
    if (calMin && calMax &&
        (calMax.x - calMin.x) > 12 && (calMax.y - calMin.y) > 12) {
        cal.minX = calMin.x; cal.maxX = calMax.x;
        cal.minY = calMin.y; cal.maxY = calMax.y;
        cal.minZ = calMin.z; cal.maxZ = calMax.z;
        cal.calibrated = true;
        recomputeCal();
        try { fs.writeText(CAL_PATH, JSON.stringify(cal)); } catch (e) {}
    }
    baseB = null;
}

function setCompassLeds(heading) {
    var diff = Math.abs(((heading + 180) % 360) - 180);
    var onN = diff < 12;
    for (var i = 0; i < 5; i++) {
        if (onN) {
            neopixel.setPixel(i, 0, 200, 120);
            neopixel.setPixel(9 - i, 0, 200, 120);
        } else {
            var k = (i === 4) ? 55 : 10;
            neopixel.setPixel(i, 0, k, k * 2);
            neopixel.setPixel(9 - i, 0, k, k * 2);
        }
    }
    neopixel.show();
}

function setDetectorLeds(uT) {
    var lvl = clamp(uT / 120, 0, 1) * 5;
    for (var i = 0; i < 5; i++) {
        var on = clamp(lvl - i, 0, 1);
        var r = 0, g = 0, b = 0;
        if (on > 0.05) {
            if (i <= 1) { g = Math.round(on * 180); b = Math.round(on * 240); }
            else if (i <= 3) { r = Math.round(on * 240); g = Math.round(on * 180); }
            else { r = Math.round(on * 255); g = Math.round(on * 25); }
        }
        neopixel.setPixel(i, r, g, b);
        neopixel.setPixel(9 - i, r, g, b);
    }
    neopixel.show();
}

function loop() {
    var now = m5stack.millis();

    if (buttons.wasPressed(0) && magOk) {
        if (mode === 0) {
            if (calibrating) finishCalibration();
            else startCalibration(now);
        } else {
            var mz = mag.read();
            baseB = { x: mz.x, y: mz.y, z: mz.z };
            peakDeltaUt = 0;
            hist = [];
        }
    }

    if (buttons.wasPressed(2)) {
        mode = mode === 0 ? 1 : 0;
        calibrating = false;
        try { audio.stop(); } catch (e) {}
        if (mode === 1) {
            baseB = null;
            peakDeltaUt = 0;
            hist = [];
        }
    }

    if (buttons.isPressed(1)) {
        if (bDownAt < 0) bDownAt = now;
        else if (now - bDownAt >= 850) cleanup();
    } else if (bDownAt >= 0) {
        if (now - bDownAt < 600) {
            if (mode === 0 && imuOk) tiltComp = !tiltComp;
            else if (mode === 1) {
                audioOn = !audioOn;
                if (!audioOn) try { audio.stop(); } catch (e) {}
            }
        }
        bDownAt = -1;
    }

    display.clear(0x0000);
    display.fillRect(0, 0, 320, 24, 0x0841);
    display.setTextSize(1);
    display.setText(8, 7, mode === 0 ? "COMPASS" : "MAGNET FINDER", 0x07FF);
    if (mode === 0) {
        display.setText(120, 7, cal.calibrated ? "CAL:OK" : "CAL:NONE", cal.calibrated ? 0x07E0 : 0xFFE0);
        display.setText(210, 7, tiltComp ? "3D:TILT" : "2D:FLAT", 0x7BEF);
    } else {
        display.setText(140, 7, audioOn ? "BEEP:ON" : "BEEP:OFF", audioOn ? 0x07E0 : 0x7BEF);
    }
    display.drawLine(0, 24, 319, 24, 0x2945);

    if (!magOk) {
        display.setText(16, 90, "BMM150 Magnetometer not found!", 0xF800);
        display.setText(16, 110, "Check I2C @ 0x10", 0x7BEF);
        display.flush();
        return;
    }

    var m = mag.read();

    if (calibrating) {
        if (m.x < calMin.x) calMin.x = m.x; if (m.x > calMax.x) calMax.x = m.x;
        if (m.y < calMin.y) calMin.y = m.y; if (m.y > calMax.y) calMax.y = m.y;
        if (m.z < calMin.z) calMin.z = m.z; if (m.z > calMax.z) calMax.z = m.z;
        var el = now - calStart;
        var pct = clamp(Math.round((el * 100) / calDuration), 0, 100);
        if (el >= calDuration) {
            finishCalibration();
        } else {
            display.setText(20, 48, "ROTATE FIRE IN FIGURE-8...", 0xFFE0);
            display.setText(20, 68, "Spin all 3 axes evenly to remove", 0x7BEF);
            display.setText(20, 82, "speaker & hard-iron distortion.", 0x7BEF);
            display.fillRect(20, 108, 280, 18, 0x1082);
            display.fillRect(22, 110, Math.round(2.76 * pct), 14, 0x07E0);
            display.setText(20, 138, "X span: " + (calMax.x - calMin.x), 0x07FF);
            display.setText(20, 154, "Y span: " + (calMax.y - calMin.y), 0x07FF);
            display.setText(20, 170, "Z span: " + (calMax.z - calMin.z), 0x07FF);
            display.setText(20, 222, "A:Finish Early   C:Cancel   holdB:Menu", 0x39E7);
            for (var li = 0; li < 10; li++) {
                var spin = (li === Math.floor((now / 80) % 10));
                neopixel.setPixel(li, spin ? 255 : 0, spin ? 180 : 0, 0);
            }
            neopixel.show();
            display.flush();
            return;
        }
    }

    // Calibrated magnetic vector (~0.3 uT/LSB for BMM150 regular preset)
    var mx = (m.x - cal.ox) * cal.sx;
    var my = (m.y - cal.oy) * cal.sy;
    var mz = (m.z - cal.oz) * cal.sz;

    if (mode === 0) {
        var xh = mx, yh = my;
        if (imuOk && tiltComp) {
            var d = imu.read();
            fax = fax * 0.75 + d.ax * 0.25;
            fay = fay * 0.75 + d.ay * 0.25;
            faz = faz * 0.75 + d.az * 0.25;
            var amag = Math.sqrt(fax * fax + fay * fay + faz * faz);
            if (amag > 0.2) {
                var axn = fax / amag, ayn = fay / amag, azn = faz / amag;
                var pitch = Math.asin(clamp(-axn, -1, 1));
                var roll  = Math.atan2(ayn, azn);
                var cp = Math.cos(pitch), sp = Math.sin(pitch);
                var cr = Math.cos(roll),  sr = Math.sin(roll);
                xh = mx * cp + mz * sp;
                yh = mx * sr * sp + my * cr - mz * sr * cp;
            }
        }
        var rawRad = Math.atan2(yh, xh);
        filtCos = filtCos * 0.72 + Math.cos(rawRad) * 0.28;
        filtSin = filtSin * 0.72 + Math.sin(rawRad) * 0.28;
        var heading = Math.atan2(filtSin, filtCos) * 180 / Math.PI;
        if (heading < 0) heading += 360;
        var hInt = Math.round(heading) % 360;
        setCompassLeds(hInt);

        // Draw Compass Dial (left)
        var cx = 104, cy = 126, r = 74;
        display.drawCircle(cx, cy, r, 0x39E7);
        display.drawCircle(cx, cy, r - 6, 0x18E3);
        // Fixed lubber triangle mark at top of dial
        display.fillRect(cx - 2, cy - r - 5, 4, 8, 0xFFE0);

        // Rotating N / E / S / W markers
        var dirs = [
            { lbl: "N", a: 0,   col: 0xF800 },
            { lbl: "E", a: 90,  col: 0x07FF },
            { lbl: "S", a: 180, col: 0xFFFF },
            { lbl: "W", a: 270, col: 0x07FF }
        ];
        for (var k = 0; k < 4; k++) {
            var ang = (dirs[k].a - heading - 90) * Math.PI / 180;
            var tx = cx + Math.round((r - 16) * Math.cos(ang));
            var ty = cy + Math.round((r - 16) * Math.sin(ang));
            display.setText(tx - 3, ty - 4, dirs[k].lbl, dirs[k].col);
        }

        // Red North needle pointing toward Magnetic North
        var nAng = (-heading - 90) * Math.PI / 180;
        var nx = Math.round(44 * Math.cos(nAng));
        var ny = Math.round(44 * Math.sin(nAng));
        display.drawLine(cx, cy, cx + nx, cy + ny, 0xF800);
        display.drawLine(cx + 1, cy, cx + nx + 1, cy + ny, 0xF800);
        display.drawLine(cx, cy, cx - Math.round(nx * 0.7), cy - Math.round(ny * 0.7), 0xFFFF);
        display.fillCircle(cx, cy, 4, 0x07FF);

        // Readout panel (right)
        var rx = 194;
        display.setTextSize(3);
        display.setText(rx, 46, hInt + "d", 0xFFFF);
        display.setTextSize(2);
        display.setText(rx, 80, cardinal(hInt), 0x07E0);
        display.setTextSize(1);

        var bUt = Math.round(Math.sqrt(mx * mx + my * my + mz * mz) * 0.3);
        display.setText(rx, 114, "|B|: ~" + bUt + " uT", 0x07FF);
        display.setText(rx, 132, "X:" + Math.round(mx) + " Y:" + Math.round(my), 0x7BEF);
        display.setText(rx, 146, "Z:" + Math.round(mz), 0x7BEF);
        if (!cal.calibrated) {
            display.setText(rx, 170, "Uncalibrated!", 0xFFE0);
            display.setText(rx, 184, "Press A to spin", 0xFFE0);
        }
        display.setText(8, 224, "A:Calibrate  B:TiltComp  C:Magnet  holdB:Menu", 0x39E7);
    } else {
        // Wait >= 260 ms after boot before latching first ambient baseline
        if (baseB === null && (now - bootMs >= 260)) {
            baseB = { x: m.x, y: m.y, z: m.z };
        }
        var dx = baseB ? (m.x - baseB.x) : 0;
        var dy = baseB ? (m.y - baseB.y) : 0;
        var dz = baseB ? (m.z - baseB.z) : 0;
        var deltaRaw = Math.sqrt(dx * dx + dy * dy + dz * dz);
        var uT = Math.round(deltaRaw * 0.3 * 10) / 10;
        if (uT > peakDeltaUt) peakDeltaUt = uT;

        hist.push(uT);
        if (hist.length > MAX_HIST) hist.shift();
        setDetectorLeds(uT);

        // Optional Geiger/proximity beep scaled by magnetic strength
        if (audioOn && uT > 6) {
            var period = clamp(Math.round(520 - uT * 4), 70, 500);
            if (now - lastBeepAt >= period) {
                lastBeepAt = now;
                var freq = clamp(Math.round(280 + uT * 9), 280, 1800);
                try { audio.tone(freq, 35); } catch (e) {}
            }
        }

        // Big uT readout + meter
        var dCol = uT > 60 ? 0xF800 : (uT > 18 ? 0xFFE0 : 0x07E0);
        display.setTextSize(2);
        display.setText(12, 34, "Mag: " + uT + " uT", dCol);
        display.setTextSize(1);
        display.setText(224, 40, "Peak:" + peakDeltaUt + "uT", 0xFD20);

        // Bar gauge
        display.fillRect(12, 62, 296, 16, 0x1082);
        var bw = clamp(Math.round((uT / 150) * 292), 0, 292);
        if (bw > 0) display.fillRect(14, 64, bw, 12, dCol);

        // Sparkline box
        var gx = 12, gy = 90, gw = 296, gh = 112;
        display.fillRect(gx, gy, gw, gh, 0x0841);
        display.drawLine(gx, gy, gx + gw, gy, 0x2945);
        display.drawLine(gx, gy + gh, gx + gw, gy + gh, 0x2945);
        var maxScale = Math.max(40, peakDeltaUt * 1.1);
        for (var i = 1; i < hist.length; i++) {
            var x0 = gx + 4 + Math.round(((i - 1) * (gw - 8)) / (MAX_HIST - 1));
            var x1 = gx + 4 + Math.round((i * (gw - 8)) / (MAX_HIST - 1));
            var y0 = gy + gh - 4 - clamp(Math.round((hist[i - 1] / maxScale) * (gh - 8)), 0, gh - 8);
            var y1 = gy + gh - 4 - clamp(Math.round((hist[i] / maxScale) * (gh - 8)), 0, gh - 8);
            display.drawLine(x0, y0, x1, y1, 0x07FF);
        }

        display.setText(16, 96, "dX:" + Math.round(dx * 0.3) + " dY:" + Math.round(dy * 0.3) + " dZ:" + Math.round(dz * 0.3) + " uT", 0x7BEF);
        display.setText(8, 224, "A:Zero Base  B:Audio  C:Compass  holdB:Menu", 0x39E7);
    }

    display.flush();
}

m5stack.setLoop(loop);
console.log("compass + magnet finder started");
