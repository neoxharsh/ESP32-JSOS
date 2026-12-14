// blefinder.js — Bluetooth LE Beacon Scanner & Hot/Cold Proximity Radar
// Hardware: NimBLE 2.4 GHz radio + NeoPixels + Speaker
//
// Modes:
//   0. SCANNER : Live list of nearby BLE devices (tap B: select, A: track)
//   1. RADAR   : Concentric Hot/Cold proximity tracker + RSSI sparkline + beep
//
// Buttons:
//   A       = SCANNER: lock selected device -> RADAR | RADAR: back to list
//   tap B   = SCANNER: next device                    | RADAR: toggle Geiger beep
//   C       = SCANNER: toggle sort (RSSI vs Named)    | RADAR: reset min/max
//   hold B  = stop scan & return to menu

try { neopixel.setup(15, 10, 120); } catch (e) {}

var bleReadyAttempted = false;
var mode = 0; // 0 = scanner, 1 = radar
var sortNamedFirst = true;
var devs = {};       // addr -> { address, name, rssi, avgRssi, lastSeen, count }
var devList = [];
var sel = 0;
var scrollTop = 0;

var targetAddr = "";
var targetName = "";
var targetSeenAt = 0;
var targetLastRssi = -99;
var targetAvgRssi = -99;
var hist = [];
var MAX_HIST = 60;
var audioOn = false;
var lastBeepAt = 0;
var lastUiPull = 0;
var bDownAt = -1;

function clamp(v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); }

function cleanup() {
    try { ble.stopScan(); } catch (e) {}
    try { audio.stop(); } catch (e) {}
    try { neopixel.off(); } catch (e) {}
}

function ensureBleScan(durationMs) {
    try {
        if (!bleReadyAttempted) {
            bleReadyAttempted = true;
            ble.init();
        }
        if (ble.ready() && !ble.scanBusy()) {
            ble.startScan(durationMs);
        }
    } catch (e) {}
}

function ingestScanResults(now) {
    var raw = null;
    try { raw = ble.scanResults(); } catch (e) { raw = null; }
    if (!raw || !raw.length) return;

    for (var i = 0; i < raw.length; i++) {
        var r = raw[i];
        var d = devs[r.address];
        if (!d) {
            d = {
                address: r.address,
                name: r.name || "",
                rssi: r.rssi,
                avgRssi: r.rssi,
                lastSeen: now,
                count: 1
            };
            devs[r.address] = d;
        } else {
            if (r.name && !d.name) d.name = r.name;
            if (d.rssi !== r.rssi || (now - d.lastSeen) > 400) {
                d.avgRssi = Math.round(d.avgRssi * 0.55 + r.rssi * 0.45);
                d.count++;
            }
            d.rssi = r.rssi;
            d.lastSeen = now;
        }

        if (mode === 1 && r.address === targetAddr) {
            targetLastRssi = r.rssi;
            targetAvgRssi = (targetAvgRssi < -95)
                ? r.rssi
                : (targetAvgRssi * 0.6 + r.rssi * 0.4);
            targetSeenAt = now;
        }
    }

    // Prune devices unseen > 18s
    var list = [];
    var keys = Object.keys(devs);
    for (var k = 0; k < keys.length; k++) {
        var item = devs[keys[k]];
        if (now - item.lastSeen > 18000) {
            delete devs[keys[k]];
        } else {
            list.push(item);
        }
    }
    list.sort(function (a, b) {
        if (sortNamedFirst) {
            var an = a.name ? 1 : 0, bn = b.name ? 1 : 0;
            if (an !== bn) return bn - an;
        }
        return b.rssi - a.rssi;
    });
    devList = list;
    if (sel >= devList.length) sel = 0;
}

function setRadarLeds(rssi, stale) {
    if (stale || rssi < -95) {
        neopixel.fill(0, 0, 12);
        neopixel.show();
        return;
    }
    var norm = clamp((rssi + 92) / 52, 0, 1);
    var lvl = norm * 5;
    for (var i = 0; i < 5; i++) {
        var on = clamp(lvl - i, 0, 1);
        var r = 0, g = 0, b = 0;
        if (on > 0.05) {
            if (i <= 1) { g = Math.round(on * 90); b = Math.round(on * 240); }
            else if (i <= 3) { r = Math.round(on * 240); g = Math.round(on * 170); }
            else { r = Math.round(on * 255); g = Math.round(on * 20); b = Math.round(on * 90); }
        }
        neopixel.setPixel(i, r, g, b);
        neopixel.setPixel(9 - i, r, g, b);
    }
    neopixel.show();
}

function drawScanner(now) {
    neopixel.fill(0, 6, 18);
    neopixel.show();

    if (devList.length === 0) {
        display.setText(22, 96, ble.ready() ? "Scanning for BLE devices..." : "Starting BLE radio...", 0xFFE0);
        display.setText(8, 224, "A:Track   B:Next   C:Sort   holdB:Menu", 0x39E7);
        return;
    }

    var rows = 6;
    if (sel < scrollTop) scrollTop = sel;
    if (sel >= scrollTop + rows) scrollTop = sel - rows + 1;

    for (var i = 0; i < rows && (scrollTop + i) < devList.length; i++) {
        var idx = scrollTop + i;
        var d = devList[idx];
        var y = 30 + i * 28;
        var foc = (idx === sel);
        var age = (now - d.lastSeen) / 1000;
        if (foc) display.fillRect(6, y - 2, 308, 24, 0x1082);

        var bars = clamp(Math.ceil((d.rssi + 96) / 14), 0, 4);
        for (var b = 0; b < 4; b++) {
            var bh = 4 + b * 4;
            display.fillRect(12 + b * 5, y + 17 - bh, 3, bh,
                             b < bars ? (foc ? 0x07E0 : 0x07FF) : 0x2925);
        }

        var name = d.name ? d.name : ("[" + d.address.slice(-8) + "]");
        if (name.length > 18) name = name.substring(0, 17) + ".";
        var nameCol = foc ? 0x07E0 : (d.name ? 0xFFFF : 0x7BEF);
        if (age > 6 && !foc) nameCol = 0x528A;
        display.setText(38, y + 4, name, nameCol);
        display.setText(192, y + 4, d.address.slice(-8), 0x39E7);
        display.setText(260, y + 4, d.rssi + "dB", d.rssi > -60 ? 0x07E0 : 0xFFE0);
    }

    display.setText(10, 204, devList.length + " BLE devices  Sort:" +
                    (sortNamedFirst ? "Named" : "RSSI"), 0x7BEF);
    display.setText(8, 224, "A:Track   B:Next   C:Sort   holdB:Menu", 0x39E7);
}

function drawRadar(now) {
    var staleMs = now - targetSeenAt;
    var stale = staleMs > 6000;
    var rssi = Math.round(targetAvgRssi);
    setRadarLeds(rssi, stale);

    // Record smoothed sample every 400ms
    if (now - lastUiPull >= 400) {
        lastUiPull = now;
        hist.push(stale ? -100 : rssi);
        if (hist.length > MAX_HIST) hist.shift();
    }

    // Optional proximity Geiger ping
    if (audioOn && !stale && rssi > -95) {
        var period = clamp(Math.round(((-rssi) - 35) * 15), 90, 900);
        if (now - lastBeepAt >= period) {
            lastBeepAt = now;
            var freq = clamp(Math.round(1700 - (-rssi - 35) * 20), 320, 1750);
            try { audio.tone(freq, 32); } catch (e) {}
        }
    }

    var zone = "LOST";
    var zCol = 0x528A;
    if (!stale) {
        if (rssi >= -50)      { zone = "HOT (<0.5m)"; zCol = 0xF81F; }
        else if (rssi >= -65) { zone = "NEAR (1-2m)"; zCol = 0x07E0; }
        else if (rssi >= -78) { zone = "WARM (3-5m)"; zCol = 0xFFE0; }
        else                  { zone = "FAR (>6m)";   zCol = 0x07FF; }
    }

    // Concentric Radar (left)
    var cx = 78, cy = 122, r = 64;
    display.drawCircle(cx, cy, r, 0x2104);
    display.drawCircle(cx, cy, 42, 0x2104);
    display.drawCircle(cx, cy, 20, 0x39E7);
    display.drawLine(cx - r, cy, cx + r, cy, 0x18E3);
    display.drawLine(cx, cy - r, cx, cy + r, 0x18E3);

    if (!stale) {
        // Animated expanding pulse ring proportional to closeness
        var pulseR = ((Math.floor(now / 35) % 60) * r) / 60;
        display.drawCircle(cx, cy, Math.round(pulseR), zCol);
        var distNorm = clamp((-rssi - 38) / 56, 0, 1);
        var dotR = Math.round(distNorm * (r - 8));
        var sweep = (now / 450);
        var px = cx + Math.round(dotR * Math.cos(sweep));
        var py = cy + Math.round(dotR * Math.sin(sweep));
        display.fillCircle(px, py, 6, zCol);
        display.fillCircle(px, py, 2, 0xFFFF);
    } else {
        display.setText(cx - 16, cy - 4, "WAIT..", 0xFD20);
    }

    // Right panel: Target info + RSSI + sparkline
    var rx = 156;
    display.setText(rx, 32, (targetName || "[unnamed]").substring(0, 22), 0xFFFF);
    display.setText(rx, 46, targetAddr, 0x7BEF);

    display.setTextSize(3);
    display.setText(rx, 64, (stale ? "--" : rssi) + "dB", zCol);
    display.setTextSize(1);
    display.setText(rx, 96, zone, zCol);
    display.setText(rx, 112, "Seen: " + (Math.round(staleMs / 100) / 10) + "s ago", 0x7BEF);

    // Mini Sparkline
    var gx = rx, gy = 128, gw = 154, gh = 72;
    display.fillRect(gx, gy, gw, gh, 0x0841);
    display.drawLine(gx, gy, gx + gw, gy, 0x2945);
    display.drawLine(gx, gy + gh, gx + gw, gy + gh, 0x2945);
    for (var i = 1; i < hist.length; i++) {
        var x0 = gx + 3 + Math.round(((i - 1) * (gw - 6)) / (MAX_HIST - 1));
        var x1 = gx + 3 + Math.round((i * (gw - 6)) / (MAX_HIST - 1));
        var y0 = gy + gh - 3 - clamp(Math.round(((hist[i - 1] + 100) / 68) * (gh - 6)), 0, gh - 6);
        var y1 = gy + gh - 3 - clamp(Math.round(((hist[i] + 100) / 68) * (gh - 6)), 0, gh - 6);
        display.drawLine(x0, y0, x1, y1, zCol);
    }

    display.setText(8, 224, "A:BackList  B:Beep(" + (audioOn ? "ON" : "OFF") + ")  C:Clr  holdB:Menu", 0x39E7);
}

function loop() {
    var now = m5stack.millis();

    ensureBleScan(mode === 1 ? 1200 : 1800);
    ingestScanResults(now);

    if (buttons.wasPressed(0)) {
        if (mode === 0 && devList[sel]) {
            targetAddr = devList[sel].address;
            targetName = devList[sel].name;
            targetLastRssi = devList[sel].rssi;
            targetAvgRssi = devList[sel].rssi;
            targetSeenAt = devList[sel].lastSeen;
            hist = [targetLastRssi];
            mode = 1;
            try { ble.stopScan(); } catch (e) {}
            ensureBleScan(1200);
        } else if (mode === 1) {
            mode = 0;
            try { audio.stop(); } catch (e) {}
        }
    }

    if (buttons.wasPressed(2)) {
        if (mode === 0) sortNamedFirst = !sortNamedFirst;
        else hist = [];
    }

    if (buttons.isPressed(1)) {
        if (bDownAt < 0) bDownAt = now;
        else if (now - bDownAt >= 850) cleanup();
    } else if (bDownAt >= 0) {
        if (now - bDownAt < 600) {
            if (mode === 0 && devList.length > 0) sel = (sel + 1) % devList.length;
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
    display.setText(8, 7, mode === 0 ? "BLE SCANNER" : "BLE RADAR", 0x07FF);
    display.setText(160, 7, "State: " + ble.status().state, 0x7BEF);
    display.drawLine(0, 24, 319, 24, 0x2945);

    if (mode === 0) drawScanner(now);
    else drawRadar(now);

    display.flush();
}

m5stack.setLoop(loop);
console.log("BLE finder + proximity radar started");
