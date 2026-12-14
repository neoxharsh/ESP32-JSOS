// wifimeter.js — 2.4 GHz Wi-Fi Channel Congestion & Signal Walk-Test Analyzer
//
// Modes (C cycles):
//   0. CHANNELS : 2.4 GHz Ch 1..13 spectral lobe graph + Best Channel advice
//   1. AP LIST  : Sorted AP table (tap B: select, A: lock AP -> Walk Meter)
//   2. WALK     : Live target RSSI gauge + history sparkline + NeoPixel meter
//
// Buttons:
//   A       = CHANNELS: scan now | AP LIST: lock AP -> Walk | WALK: toggle beep
//   tap B   = AP LIST: next AP   | WALK: force scan         | CHANNELS: -
//   C       = cycle mode (CHANNELS -> AP LIST -> WALK)
//   hold B  = return to menu

try { neopixel.setup(15, 10, 120); } catch (e) {}

var mode = 0; // 0=CHANNELS, 1=LIST, 2=WALK
var scanning = false;
var lastScanAt = 0;
var aps = [];
var sel = 0;
var scrollTop = 0;

var targetBssid = "";
var targetSsid = "";
var walkHist = [];
var MAX_HIST = 72;
var walkMin = 0, walkMax = -120, walkSum = 0, walkCnt = 0;
var walkBeep = false;
var lastWalkPoll = 0;
var lastBeepAt = 0;
var bDownAt = -1;

var COLORS = [0x07FF, 0x07E0, 0xFFE0, 0xFD20, 0xF81F, 0xF800, 0x7FFF, 0xAFE5];

function clamp(v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); }

function cleanup() {
    try { audio.stop(); } catch (e) {}
    try { neopixel.off(); } catch (e) {}
}

function triggerScan() {
    if (scanning) return;
    try {
        wifi.startScan();
        scanning = true;
    } catch (e) {}
}

triggerScan();

function rssiToPct(r) {
    return clamp(Math.round(((r + 95) / 60) * 100), 0, 100);
}

function setSignalLeds(rssi) {
    if (!rssi || rssi <= -100) {
        neopixel.fill(0, 0, 0);
        neopixel.show();
        return;
    }
    var pct = rssiToPct(rssi) / 100;
    var lvl = pct * 5;
    for (var i = 0; i < 5; i++) {
        var on = clamp(lvl - i, 0, 1);
        var r = 0, g = 0;
        if (on > 0.05) {
            if (i < 2) { r = Math.round(on * 240); g = Math.round(on * 40); }
            else if (i === 2) { r = Math.round(on * 240); g = Math.round(on * 190); }
            else { g = Math.round(on * 230); }
        }
        neopixel.setPixel(i, r, g, 0);
        neopixel.setPixel(9 - i, r, g, 0);
    }
    neopixel.show();
}

function recordWalkSample(rssi) {
    walkHist.push(rssi);
    if (walkHist.length > MAX_HIST) walkHist.shift();
    if (walkCnt === 0 || rssi < walkMin) walkMin = rssi;
    if (walkCnt === 0 || rssi > walkMax) walkMax = rssi;
    walkSum += rssi;
    walkCnt++;
}

function bestChannel() {
    var load = [];
    for (var c = 1; c <= 11; c++) load[c] = 0;
    for (var i = 0; i < aps.length; i++) {
        var ap = aps[i];
        var ch = ap.channel || 1;
        var w = Math.max(1, ap.rssi + 100);
        for (var d = -2; d <= 2; d++) {
            var cc = ch + d;
            if (cc >= 1 && cc <= 11) {
                load[cc] += w * (3 - Math.abs(d));
            }
        }
    }
    var cand = [1, 6, 11];
    var best = 1, bestScore = load[1];
    for (var k = 1; k < cand.length; k++) {
        if (load[cand[k]] < bestScore) {
            bestScore = load[cand[k]];
            best = cand[k];
        }
    }
    return best;
}

function drawChannels() {
    var gx = 20, gy = 30, gw = 286, gh = 152;
    var baseY = gy + gh;
    display.fillRect(gx, gy, gw, gh, 0x0841);
    display.drawLine(gx, baseY, gx + gw, baseY, 0x39E7);

    // Subtle dBm grid lines (-40, -60, -80)
    for (var g = 1; g <= 3; g++) {
        var ly = baseY - Math.round((g / 4) * gh);
        for (var lx = gx; lx < gx + gw; lx += 6) display.setPixel(lx, ly, 0x2104);
    }

    // X ticks for channels 1..13
    for (var ch = 1; ch <= 13; ch++) {
        var cx = gx + 14 + Math.round(((ch - 1) * (gw - 28)) / 12);
        var prim = (ch === 1 || ch === 6 || ch === 11);
        display.drawLine(cx, baseY, cx, baseY + 4, prim ? 0x07E0 : 0x7BEF);
        display.setText(cx - (ch >= 10 ? 5 : 2), baseY + 6, "" + ch, prim ? 0x07E0 : 0x7BEF);
    }

    // Plot overlapping spectral curves for top 10 strongest APs
    var lim = Math.min(aps.length, 10);
    var chPxSpan = Math.round(((gw - 28) / 12) * 2.0); // +/- 2 channels (~20 MHz)
    for (var i = lim - 1; i >= 0; i--) {
        var ap = aps[i];
        var chn = clamp(ap.channel || 1, 1, 13);
        var centerX = gx + 14 + Math.round(((chn - 1) * (gw - 28)) / 12);
        var amp = clamp(Math.round(((ap.rssi + 96) / 68) * (gh - 18)), 8, gh - 14);
        var col = COLORS[i % COLORS.length];
        var prevX = -1, prevY = -1;
        for (var dx = -chPxSpan; dx <= chPxSpan; dx += 2) {
            var u = dx / chPxSpan; // -1..1
            var h = Math.round(amp * (1 - u * u) * (1 - u * u));
            var px = clamp(centerX + dx, gx, gx + gw - 1);
            var py = baseY - h;
            if (prevX >= 0) {
                display.drawLine(prevX, prevY, px, py, col);
            }
            prevX = px;
            prevY = py;
        }
        var label = ap.ssid ? ap.ssid.substring(0, 7) : "hid";
        display.setText(clamp(centerX - 18, gx + 2, gx + gw - 44), baseY - amp - 10, label, col);
    }

    var best = bestChannel();
    display.setText(10, 202, aps.length + " APs detected   Rec Ch: " + best + " (free)", 0x07E0);
    display.setText(8, 224, "A:Rescan  C:AP List  holdB:Menu", 0x39E7);
}

function drawList() {
    if (aps.length === 0) {
        display.setText(18, 96, scanning ? "Scanning 2.4 GHz..." : "No APs found yet", 0xFFE0);
        display.setText(8, 224, "A:Rescan  C:Walk Meter  holdB:Menu", 0x39E7);
        return;
    }

    var rows = 6;
    if (sel < scrollTop) scrollTop = sel;
    if (sel >= scrollTop + rows) scrollTop = sel - rows + 1;

    for (var i = 0; i < rows && (scrollTop + i) < aps.length; i++) {
        var idx = scrollTop + i;
        var ap = aps[idx];
        var y = 30 + i * 28;
        var foc = (idx === sel);
        if (foc) display.fillRect(6, y - 2, 308, 24, 0x1082);

        // 4 signal bars
        var bars = clamp(Math.ceil((ap.rssi + 96) / 14), 0, 4);
        for (var b = 0; b < 4; b++) {
            var bh = 4 + b * 4;
            display.fillRect(12 + b * 5, y + 17 - bh, 3, bh,
                             b < bars ? (foc ? 0x07E0 : 0x07FF) : 0x2925);
        }

        var ssid = ap.ssid || "(hidden)";
        if (ssid.length > 20) ssid = ssid.substring(0, 19) + ".";
        display.setText(38, y + 4, ssid, foc ? 0x07E0 : 0xFFFF);
        display.setText(196, y + 4, "Ch" + (ap.channel || "?"), 0xFFE0);
        display.setText(238, y + 4, ap.rssi + "dB", 0x7BEF);
        if (ap.auth !== 0) display.setText(298, y + 4, "*", 0xFD20);
    }

    display.setText(10, 204, (sel + 1) + "/" + aps.length + " APs  (* = secured)", 0x7BEF);
    display.setText(8, 224, "A:Walk Target  B:Next  C:Walk  holdB:Menu", 0x39E7);
}

function drawWalk(st, now) {
    // Auto-select connected STA AP or strongest AP if none chosen
    if (!targetBssid && !targetSsid) {
        if (st.state === "connected" && st.ssid) {
            targetSsid = st.ssid;
        } else if (aps.length > 0) {
            targetBssid = aps[0].bssid || "";
            targetSsid = aps[0].ssid || "(hidden)";
        }
    }

    var liveRssi = null;
    var liveCh = 0;
    var isConnectedTarget = (st.state === "connected" && st.ssid && st.ssid === targetSsid);

    if (isConnectedTarget && st.rssi) {
        liveCh = st.channel || 0;
        if (now - lastWalkPoll >= 320) {
            lastWalkPoll = now;
            liveRssi = st.rssi;
            recordWalkSample(liveRssi);
        } else if (walkHist.length > 0) {
            liveRssi = walkHist[walkHist.length - 1];
        }
    } else {
        // Periodic background rescan for external AP
        if (!scanning && now - lastScanAt >= 2600) triggerScan();
        for (var i = 0; i < aps.length; i++) {
            if ((targetBssid && aps[i].bssid === targetBssid) ||
                (!targetBssid && aps[i].ssid === targetSsid)) {
                liveRssi = aps[i].rssi;
                liveCh = aps[i].channel || 0;
                break;
            }
        }
    }

    var curRssi = liveRssi !== null ? liveRssi : (walkHist.length ? walkHist[walkHist.length - 1] : -99);
    setSignalLeds(curRssi);

    if (walkBeep && curRssi > -95) {
        var bp = clamp(Math.round(((-curRssi) - 30) * 14), 120, 900);
        if (now - lastBeepAt >= bp) {
            lastBeepAt = now;
            var bf = clamp(Math.round(1600 - (-curRssi - 30) * 18), 320, 1600);
            try { audio.tone(bf, 35); } catch (e) {}
        }
    }

    var pct = rssiToPct(curRssi);
    var col = pct > 65 ? 0x07E0 : (pct > 35 ? 0xFFE0 : 0xF800);

    display.setText(12, 30, "Target: " + (targetSsid || "None").substring(0, 22) +
                    (liveCh ? (" (Ch" + liveCh + ")") : ""), 0x07FF);
    display.setText(252, 30, isConnectedTarget ? "LIVE 3Hz" : "SCAN", isConnectedTarget ? 0x07E0 : 0xFD20);

    display.setTextSize(3);
    display.setText(12, 48, (curRssi > -99 ? (curRssi + " dBm") : "-- dBm"), col);
    display.setTextSize(2);
    display.setText(224, 54, pct + "%", col);
    display.setTextSize(1);

    // Signal strength bar
    display.fillRect(12, 82, 296, 12, 0x1082);
    display.fillRect(14, 84, Math.round(2.92 * pct), 8, col);

    // Stats line
    var avg = walkCnt > 0 ? Math.round(walkSum / walkCnt) : curRssi;
    display.setText(12, 100, "Min:" + (walkCnt ? walkMin : "--") +
                    "  Avg:" + (walkCnt ? avg : "--") +
                    "  Max:" + (walkCnt ? walkMax : "--") +
                    " dBm   Beep:" + (walkBeep ? "ON" : "OFF"), 0x7BEF);

    // Rolling Sparkline
    var gx = 12, gy = 114, gw = 296, gh = 92;
    display.fillRect(gx, gy, gw, gh, 0x0841);
    display.drawLine(gx, gy, gx + gw, gy, 0x2945);
    display.drawLine(gx, gy + gh, gx + gw, gy + gh, 0x2945);
    for (var k = 1; k < walkHist.length; k++) {
        var x0 = gx + 4 + Math.round(((k - 1) * (gw - 8)) / (MAX_HIST - 1));
        var x1 = gx + 4 + Math.round((k * (gw - 8)) / (MAX_HIST - 1));
        var y0 = gy + gh - 4 - clamp(Math.round(((walkHist[k - 1] + 95) / 65) * (gh - 8)), 0, gh - 8);
        var y1 = gy + gh - 4 - clamp(Math.round(((walkHist[k] + 95) / 65) * (gh - 8)), 0, gh - 8);
        display.drawLine(x0, y0, x1, y1, col);
    }

    display.setText(8, 224, "A:Beep(" + (walkBeep ? "ON" : "OFF") + ")  B:Scan  C:Channels  holdB:Menu", 0x39E7);
}

function loop() {
    var now = m5stack.millis();

    if (scanning && !wifi.scanBusy()) {
        scanning = false;
        lastScanAt = now;
        var res = wifi.scanResults() || [];
        res.sort(function (a, b) { return b.rssi - a.rssi; });
        aps = res;
        if (sel >= aps.length) sel = 0;

        // If tracking external AP in Walk mode, append fresh scan sample
        if (mode === 2 && (targetBssid || targetSsid)) {
            var st0 = wifi.status();
            if (!(st0.state === "connected" && st0.ssid === targetSsid)) {
                for (var i = 0; i < aps.length; i++) {
                    if ((targetBssid && aps[i].bssid === targetBssid) ||
                        (!targetBssid && aps[i].ssid === targetSsid)) {
                        recordWalkSample(aps[i].rssi);
                        break;
                    }
                }
            }
        }
    }

    if (mode !== 2 && !scanning && now - lastScanAt > 9000) triggerScan();

    if (buttons.wasPressed(0)) {
        if (mode === 0) {
            triggerScan();
        } else if (mode === 1 && aps[sel]) {
            targetBssid = aps[sel].bssid || "";
            targetSsid = aps[sel].ssid || "(hidden)";
            walkHist = [];
            walkMin = 0; walkMax = -120; walkSum = 0; walkCnt = 0;
            mode = 2;
        } else if (mode === 2) {
            walkBeep = !walkBeep;
            if (!walkBeep) try { audio.stop(); } catch (e) {}
        }
    }

    if (buttons.wasPressed(2)) {
        mode = (mode + 1) % 3;
        if (mode !== 2) try { audio.stop(); } catch (e) {}
    }

    if (buttons.isPressed(1)) {
        if (bDownAt < 0) bDownAt = now;
        else if (now - bDownAt >= 850) cleanup();
    } else if (bDownAt >= 0) {
        if (now - bDownAt < 600) {
            if (mode === 1 && aps.length > 0) sel = (sel + 1) % aps.length;
            else if (mode === 2) triggerScan();
        }
        bDownAt = -1;
    }

    var st = wifi.status();
    if (mode !== 2) setSignalLeds(st.state === "connected" ? st.rssi : (aps[0] ? aps[0].rssi : -100));

    display.clear(0x0000);
    display.fillRect(0, 0, 320, 24, 0x0841);
    display.setTextSize(1);
    var titles = ["WIFI CHANNELS", "WIFI AP LIST", "WIFI WALK METER"];
    display.setText(8, 7, titles[mode], 0x07FF);
    if (scanning) {
        display.fillRect(244, 4, 70, 16, 0x8200);
        display.setText(250, 7, "SCANNING", 0xFFE0);
    } else if (st.state === "connected") {
        display.setText(196, 7, st.ssid.substring(0, 14) + " " + st.rssi, 0x07E0);
    }
    display.drawLine(0, 24, 319, 24, 0x2945);

    if (mode === 0) drawChannels();
    else if (mode === 1) drawList();
    else drawWalk(st, now);

    display.flush();
}

m5stack.setLoop(loop);
console.log("wifi channel & signal analyzer started");
