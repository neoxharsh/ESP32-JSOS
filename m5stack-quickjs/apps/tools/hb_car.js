// HB-R4304 BLE RC Car Controller for M5Stack Fire (Native C Engine)
// Protocol from https://github.com/neoxharsh/HB-RC-Controller
// Hold B 1s (handled by OS) to return to menu.

var hb = loadNative("lib/hb_car.elf");

var TARGET_ADDR = "E0:97:00:00:00:00";
var THR_SIGN = -1;
var STR_SIGN = -1;

var LIGHT_NAMES = ["CONST ON", "BLINK", "OFF"];
var SPEEDS = [30, 60, 90, 127];

var lightMode = 0;       // 0=ON, 1=BLINK, 2=OFF
var lightField = 1;
var speedIdx = 1;        // default 60
var imuMode = true;      // true=IMU Tilt, false=Button Drive
var driving = false;     // starts STOPPED (SAFE)

var zeroPitch = 0, zeroRoll = 0;
var imuZeroed = false;
var zeroToastUntil = 0;

var phase = "init";      // "init" | "scan" | "conn" | "drive" | "err"
var errMsg = "";
var lastDraw = 0;
var lastSend = 0;
var lastLoopMs = m5stack.millis();
var scanStart = 0;
var connStart = 0;
var connAddrType = 0;
var everConnected = false;
var retries = 0;

var aDownAt = -1, aHandledHold = false;
var cDownAt = -1, cHandledHold = false;

// Dirty-UI cache so we never clear or flush unnecessarily
var prevUiKey = "";
var prevBarKey = "";
var chromeDrawn = false;
var forceDraw = true;

function drawChrome() {
    display.clear(0x0000);
    display.setTextSize(2);
    display.setText(10, 6, "HB-R4304 RC", 0x07FF);
    display.drawLine(0, 28, 320, 28, 0x4208);
    display.drawLine(0, 196, 320, 196, 0x4208);
    chromeDrawn = true;
    prevUiKey = "";
}

function drawUI(stateStr, dispThr, dispStr) {
    var now = m5stack.millis();
    if (phase === "err") {
        if (prevUiKey !== "ERR:" + errMsg) {
            display.clear(0x0000);
            display.setTextSize(2);
            display.setText(10, 6, "HB-R4304 RC", 0x07FF);
            display.setText(205, 6, "ERROR", 0xF800);
            display.drawLine(0, 28, 320, 28, 0x4208);
            display.setTextSize(1);
            display.setText(10, 50, errMsg, 0xF800);
            display.setText(10, 80, "Press A to retry scan & connect", 0xFFFF);
            display.setText(10, 100, "Target: " + TARGET_ADDR, 0xBDF7);
            display.flush();
            chromeDrawn = false;
            prevUiKey = "ERR:" + errMsg;
        }
        return;
    }

    if (!chromeDrawn) drawChrome();

    var toast = now < zeroToastUntil ? 1 : 0;
    var key = stateStr + "|" + (driving ? 1 : 0) + "|" + speedIdx + "|" + lightMode + "|" + (imuMode ? 1 : 0) + "|" + toast;
    var needFlush = false;
    if (key !== prevUiKey) {
        prevUiKey = key;
        needFlush = true;

        display.fillRect(200, 4, 118, 20, 0x0000);
        display.setTextSize(2);
        display.setText(205, 6, stateStr, (stateStr === "READY") ? 0x07E0 : 0xFD20);

        if (driving) {
            display.fillRect(10, 34, 300, 24, 0x03E0);
            display.setText(72, 38, "DRIVING (LIVE)", 0xFFFF);
        } else {
            display.fillRect(10, 34, 300, 24, 0x8000);
            display.setText(58, 38, "STOPPED (SAFE)", 0xFFFF);
        }

        display.fillRect(0, 64, 320, 36, 0x0000);
        display.setText(10, 66, "Spd:" + SPEEDS[speedIdx], 0xFFFF);
        display.setText(120, 66, "Lgt:" + LIGHT_NAMES[lightMode], 0xFFFF);

        display.setTextSize(1);
        if (toast) {
            display.setText(10, 88, "IMU ZEROED! P=" + zeroPitch + " R=" + zeroRoll + " deg", 0x07E0);
        } else {
            display.setText(10, 88, imuMode ? "Mode: IMU NATIVE (Hold A=Light, C=BtnMode)" : "Mode: BUTTONS (A=Left, C=Fwd, Hold C=IMU)", 0xBDF7);
        }

        display.fillRect(0, 202, 320, 36, 0x0000);
        display.setTextSize(2);
        if (imuMode) {
            display.setText(22, 208, "ZERO", 0x07FF);
            display.setText(126, 208, driving ? "STOP" : "START", driving ? 0xF800 : 0x07E0);
            display.setText(236, 208, "SPEED", 0xFFE0);
        } else {
            display.setText(22, 208, "LEFT", 0x07FF);
            display.setText(126, 208, driving ? "STOP" : "START", driving ? 0xF800 : 0x07E0);
            display.setText(238, 208, "FWD", 0x07E0);
        }
    }

    var barKey = dispThr + "|" + dispStr + "|" + (driving ? 1 : 0);
    if (needFlush || barKey !== prevBarKey) {
        prevBarKey = barKey;
        hb.drawBars(dispThr, dispStr, driving ? 1 : 0);
        display.fillRect(10, 106, 200, 10, 0x0000);
        display.fillRect(10, 148, 200, 10, 0x0000);
        display.setTextSize(1);
        display.setText(10, 106, "THROTTLE: " + dispThr + "%" + (driving ? "" : " (SAFE 0)"), 0xBDF7);
        display.setText(10, 148, "STEERING: " + dispStr + "%" + (driving ? "" : " (SAFE 0)"), 0xBDF7);
        display.flush();
    }
}

function zeroImu() {
    if (!imuOk) return;
    var z = hb.zero();
    zeroPitch = z[0];
    zeroRoll = z[1];
    imuZeroed = true;
    zeroToastUntil = m5stack.millis() + 1000;
}

function tryConnect(addrType) {
    try {
        if (addrType !== undefined) ble.connect(TARGET_ADDR, addrType);
        else ble.connect(TARGET_ADDR);
        phase = "conn";
        connStart = m5stack.millis();
    } catch (e) {
        phase = "err";
        errMsg = "" + e;
    }
}

var imuOk = false;
try { imuOk = imu.setup(); } catch (e) { imuOk = false; }
if (!imuOk) imuMode = false;
else zeroImu();

ble.init();
drawUI("INIT...", 0, 0);

m5stack.setLoop(function () {
    var now = m5stack.millis();
    var dtMs = now - lastLoopMs;
    lastLoopMs = now;

    var st = ble.status();

    if (phase === "init") {
        if (ble.ready()) {
            if (st.state === "connected") {
                everConnected = true;
                phase = st.discovered ? "drive" : "conn";
            } else {
                ble.startScan(3000);
                scanStart = now;
                retries = 0;
                phase = "scan";
            }
        }
    } else if (phase === "scan") {
        var res = ble.scanResults() || [];
        for (var i = 0; i < res.length; i++) {
            var addr = (res[i].address || "").toUpperCase();
            if (addr === TARGET_ADDR) {
                ble.stopScan();
                connAddrType = res[i].addrType;
                tryConnect(connAddrType);
                break;
            }
        }
        if (phase === "scan" && !ble.scanBusy() && (now - scanStart > 500)) {
            connAddrType = 0;
            tryConnect(connAddrType);
        }
    } else if (phase === "conn") {
        if (st.state === "connected") {
            everConnected = true;
            if (!st.discovered && !st.discovering && (now - connStart > 2500)) {
                ble.disconnect();
            }
        } else if (now - connStart > 3500) {
            retries++;
            if (!everConnected && retries === 1) {
                // Only probe random addrType once if public never connected
                tryConnect(1);
            } else if (retries <= 4) {
                tryConnect(everConnected ? connAddrType : 0);
            } else {
                phase = "err";
                errMsg = "Connect failed (is car ON & nearby?)";
            }
        }
    } else if (phase === "drive") {
        if (st.state !== "connected") {
            // Auto-reconnect safely if link drops
            driving = false;
            hb.resetSmooth();
            retries = 0;
            tryConnect(connAddrType);
        }
    } else if (phase === "err") {
        if (buttons.wasPressed(0)) {
            ble.startScan(3000);
            scanStart = now;
            retries = 0;
            phase = "scan";
        }
    }

    st = ble.status();
    var ready = (st.state === "connected" && st.discovered);
    if (ready && phase !== "drive") {
        phase = "drive";
        if (imuOk && !imuZeroed) zeroImu();
    }

    if (phase !== "err") {
        if (buttons.wasPressed(1)) {
            driving = !driving;
            forceDraw = true;
            if (driving && imuMode && imuOk && !imuZeroed) zeroImu();
            if (!driving) hb.resetSmooth();
        }

        var aDown = buttons.isPressed(0);
        if (aDown) {
            if (aDownAt < 0) { aDownAt = now; aHandledHold = false; }
            else if (!aHandledHold && (now - aDownAt >= 500)) {
                aHandledHold = true;
                lightMode = (lightMode + 1) % 3;
                lightField = lightField ? 0 : 1;
                forceDraw = true;
            }
        } else if (aDownAt >= 0) {
            if (!aHandledHold && imuMode) { zeroImu(); forceDraw = true; }
            aDownAt = -1;
        }

        var cDown = buttons.isPressed(2);
        if (cDown) {
            if (cDownAt < 0) { cDownAt = now; cHandledHold = false; }
            else if (!cHandledHold && (now - cDownAt >= 500)) {
                cHandledHold = true;
                if (imuOk) { imuMode = !imuMode; forceDraw = true; }
            }
        } else if (cDownAt >= 0) {
            if (!cHandledHold && imuMode) { speedIdx = (speedIdx + 1) % SPEEDS.length; forceDraw = true; }
            cDownAt = -1;
        }
    }

    var btnThr = (!imuMode && buttons.isPressed(2)) ? 80 : 0;
    var btnStr = (!imuMode && buttons.isPressed(0)) ? -80 : 0;

    var sendNow = 0;
    if (ready && (now - lastSend >= 23)) {
        lastSend = now;
        sendNow = 1;
    }

    var out = hb.step(dtMs, (imuMode && imuOk) ? 1 : 0, driving ? 1 : 0,
                      btnThr, btnStr, SPEEDS[speedIdx], lightField,
                      THR_SIGN, STR_SIGN, sendNow);

    if (forceDraw || (now - lastDraw >= 220)) {
        forceDraw = false;
        lastDraw = now;
        var label = phase === "init" ? "INIT..."
                  : phase === "scan" ? "SCAN..."
                  : phase === "err"  ? "ERROR"
                  : ready ? "READY"
                  : (st.state === "connected" ? "DISC..." : "CONN...");
        drawUI(label, driving ? out[0] : out[2], driving ? out[1] : out[3]);
    }
});
