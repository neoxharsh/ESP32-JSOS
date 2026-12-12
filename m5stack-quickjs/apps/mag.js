// mag.js — BMM150 magnetometer compass with live diagnostics
//
// Buttons:  A = tare (capture current x/y/z as offset, centers the needle)
//           hold B = menu
//
// The screen shows: compass needle, raw values, and a LIVE/STALE indicator.
// "drdy" comes from the BMM150 data-ready register (0x48): it toggles at
// the sensor's output rate (~10 Hz) while the chip is converting. If drdy
// stays 0, the sensor is not in normal mode.
//
// NOTE: the BMM150 is sensitive to stray magnetic fields (M5Stack docs).
// Keep magnets away from the Fire; the speaker magnet nearby can skew
// readings — tare (A) removes constant offsets.

var magOk = false;
try { magOk = mag.setup(); } catch (e) { console.log("mag.setup threw:", e); }

var ox = 0, oy = 0, oz = 0;      // tare offsets
var tareFlashUntil = 0;
var lastRaw = { x: 99999, y: 99999, z: 99999 };
var lastChangeMs = 0;
var statusTimer = 0;
var status = null;
var dbgCount = 0;

if (magOk) {
    try {
        status = mag.status();
        console.log("mag status: drdy=" + status.drdy + " powerBit=" + status.powerBit +
                    " opMode=0x" + status.opMode.toString(16) +
                    " repXY=" + status.repXY + " repZ=" + status.repZ +
                    " chipId=0x" + (status.chipId & 0xFF).toString(16));
    } catch (e) { console.log("mag.status failed:", e); }
}

function pad2(n) { return (n < 10 ? "0" : "") + n; }

function loop() {
    var now = m5stack.millis();

    if (magOk && buttons.wasPressed(0)) {           // A = tare
        var m = mag.read();
        ox = m.x; oy = m.y; oz = m.z;
        tareFlashUntil = now + 600;
        console.log("mag tare: offset", ox, oy, oz);
    }

    display.clear(0x0000);
    display.setText(10, 6, "Magnetometer (BMM150)", 0x07FF);
    display.drawLine(8, 22, 312, 22, 0x07FF);

    if (!magOk) {
        display.setText(10, 60, "mag.setup() failed", 0xF800);
        display.setText(10, 80, "check i2c.scan() finds 0x10", 0x7BEF);
        display.flush();
        return;
    }

    var m = mag.read();
    var x = m.x - ox, y = m.y - oy, z = m.z - oz;

    // Debug: log the first few readings + every status refresh
    if (dbgCount < 6) {
        console.log("mag read #" + dbgCount + ": raw", m.x, m.y, m.z);
        dbgCount++;
    }

    // Refresh status (drdy etc.) every ~500 ms
    if (now - statusTimer > 500) {
        statusTimer = now;
        try { status = mag.status(); } catch (e) { status = null; }
    }

    // "LIVE" = values changed within the last second
    if (m.x !== lastRaw.x || m.y !== lastRaw.y || m.z !== lastRaw.z) {
        lastRaw.x = m.x; lastRaw.y = m.y; lastRaw.z = m.z;
        lastChangeMs = now;
    }
    var live = (now - lastChangeMs) < 1000;

    var heading = Math.atan2(y, x) * 180 / Math.PI;
    if (heading < 0) heading += 360;

    var cx = 100, cy = 120, r = 62;
    display.drawCircle(cx, cy, r, 0x7BEF);
    display.drawCircle(cx, cy, 3, 0x7BEF);
    var rad = heading * Math.PI / 180;
    display.drawLine(cx, cy,
                     cx + Math.round(r * Math.cos(rad)),
                     cy + Math.round(r * Math.sin(rad)), 0xF800);
    display.setText(cx - 8, cy - r - 14, "N", 0x7BEF);

    // Right column: values + status
    display.setText(180, 34, "heading " + Math.round(heading) + " deg", 0xFFFF);
    display.setText(180, 52, "x: " + x, 0x7BEF);
    display.setText(180, 68, "y: " + y, 0x7BEF);
    display.setText(180, 84, "z: " + z, 0x7BEF);

    var drdy = status ? status.drdy : false;
    display.setText(180, 104, "drdy: " + (drdy ? "1" : "0") +
                         "  " + (live ? "LIVE" : "STALE"),
                    live ? 0x07E0 : 0xF800);
    if (status && status.opMode !== undefined) {
        display.setText(180, 120, "pwr:" + (status.powerBit ? "1" : "0") +
                             " op:0x" + status.opMode.toString(16), 0x7BEF);
    }

    if (now < tareFlashUntil) {
        display.setText(10, 196, "*** TARED ***", 0x07E0);
    } else {
        display.setText(10, 196, "A: tare   hold B: menu", 0x7BEF);
    }
    display.flush();
}

m5stack.setLoop(loop);
console.log("mag demo started");