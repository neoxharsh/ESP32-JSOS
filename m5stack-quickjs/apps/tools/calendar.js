// calendar.js — calendar + clock (no RTC battery on the Fire!)
//
// The Fire has no battery-backed RTC, so the clock resets on every power
// cycle. Two ways to set it:
//   - Wi-Fi STA connected -> press A: SNTP sync via time.sync()
//   - no Wi-Fi            -> press A: manual set mode (B/C adjust a field,
//                            A moves to the next field)
//
// Buttons (view mode):  B = previous month   C = next month
//                       A = NTP sync (if Wi-Fi) or manual set
// Buttons (set mode):   A = next field   B = -1   C = +1
//                       (last field "done" -> A returns to the calendar)
// Hold B anywhere = menu (shell handles it).

var MONTHS = ["January","February","March","April","May","June",
              "July","August","September","October","November","December"];
var DAYS = ["Su","Mo","Tu","We","Th","Fr","Sa"];

var viewY = 2026, viewM = 0;      // month being displayed (0-based)
var mode = "view";                // "view" | "set"
var field = 0;                    // field index in set mode
var syncing = false;
var syncMsg = "";
var syncMsgUntil = 0;

// set-mode editable date (starts from current clock, or a sane default)
var sy = 2026, sm = 1, sd = 1, sh = 0, smi = 0;
var fields = function () { return [sy, sm, sd, sh, smi]; };
var fieldNames = ["YEAR", "MONTH", "DAY", "HOUR", "MIN "];

// Seed the displayed month from the current clock (if one is set).
(function init() {
    var now = time.now();
    if (now.y >= 2023) { viewY = now.y; viewM = now.mo - 1; }
})();

function clampField(i) {
    var f = fields();
    if (i === 0) { if (f[0] < 2020) f[0] = 2020; if (f[0] > 2099) f[0] = 2099; }
    if (i === 1) { if (f[1] < 1) f[1] = 12; if (f[1] > 12) f[1] = 1; }
    if (i === 2) {
        var dim = daysInMonth(f[0], f[1]);
        if (f[2] < 1) f[2] = dim; if (f[2] > dim) f[2] = 1;
    }
    if (i === 3) { if (f[3] < 0) f[3] = 23; if (f[3] > 23) f[3] = 0; }
    if (i === 4) { if (f[4] < 0) f[4] = 59; if (f[4] > 59) f[4] = 0; }
    sy = f[0]; sm = f[1]; sd = f[2]; sh = f[3]; smi = f[4];
    time.set(sy, sm, sd, sh, smi, 0);
    viewY = sy; viewM = sm - 1;
}

function daysInMonth(y, m1) {   // m1: 1-based
    var d = [31,28,31,30,31,30,31,31,30,31,30,31];
    if (m1 === 2 && ((y % 4 === 0 && y % 100 !== 0) || y % 400 === 0)) return 29;
    return d[m1 - 1];
}

function p2(n) { return (n < 10 ? "0" : "") + n; }

function clockSet(now) {
    return now && now.y >= 2023;   // epoch ~1970 otherwise
}

function loop() {
    var nowMs = m5stack.millis();
    var now = time.now();
    var isSet = clockSet(now);

    // ---------- button handling ----------
    if (mode === "view") {
        if (buttons.wasPressed(1)) {           // B = prev month
            viewM--; if (viewM < 0) { viewM = 11; viewY--; }
        }
        if (buttons.wasPressed(2)) {           // C = next month
            viewM++; if (viewM > 11) { viewM = 0; viewY++; }
        }
        if (buttons.wasPressed(0)) {           // A = sync or manual set
            var wstate = "none";
            try { wstate = wifi.status().state; } catch (e) {}
            if (wstate === "connected" && !syncing) {
                syncing = true;
                console.log("calendar: NTP sync started");
                var r = time.sync();           // blocking, up to ~3 s
                syncing = false;
                if (r.ok) {
                    syncMsg = "NTP OK: " + r.epoch;
                    var t2 = time.now();
                    viewY = t2.y; viewM = t2.mo - 1;
                } else {
                    syncMsg = "NTP failed: " + (r.error || "?");
                }
                syncMsgUntil = nowMs + 3000;
            } else {
                // Manual set mode: seed from current clock if valid
                if (isSet) { sy = now.y; sm = now.mo; sd = now.d; sh = now.h; smi = now.mi; }
                field = 0;
                mode = "set";
            }
        }
    } else {
        // set mode: fields 0..4 then "done" (field 5)
        if (buttons.wasPressed(0)) {           // A = next field
            field++;
            if (field > 5) field = 0;
        }
        if (field < 5) {
            if (buttons.wasPressed(1)) {       // B = -1
                var f = fields(); f[field]--; clampField(field);
            }
            if (buttons.wasPressed(2)) {       // C = +1
                var f = fields(); f[field]++; clampField(field);
            }
        } else {
            if (buttons.wasPressed(0) || buttons.wasPressed(1) || buttons.wasPressed(2)) {
                mode = "view";
            }
        }
    }

    // ---------- drawing ----------
    display.clear(0x0000);
    display.setTextSize(1);

    if (mode === "set") {
        display.setText(10, 6, "SET CLOCK", 0x07FF);
        display.drawLine(8, 22, 312, 22, 0x07FF);
        display.setText(60, 34, "A:next  B:-1  C:+1", 0x7BEF);
        var f = fields();
        for (var i = 0; i < 5; i++) {
            var yy = 62 + i * 26;
            if (i === field) {
                display.fillRect(20, yy - 4, 280, 22, 0x07E0);
                display.setText(28, yy, fieldNames[i] + ": " + p2(f[i]), 0x0000);
            } else {
                display.setText(28, yy, fieldNames[i] + ": " + p2(f[i]), 0xFFFF);
            }
        }
        if (field === 5) {
            display.fillRect(20, 62 + 5 * 26 - 4, 280, 22, 0xFFE0);
            display.setText(28, 62 + 5 * 26, "DONE  (any button)", 0x0000);
        }
        display.flush();
        return;
    }

    // ----- view mode: month grid -----
    display.setText(10, 4, MONTHS[viewM] + " " + viewY, 0x07FF);
    display.setTextSize(1);
    for (var c = 0; c < 7; c++) {
        display.setText(14 + c * 43, 26, DAYS[c], 0x7BEF);
    }
    display.drawLine(8, 40, 312, 40, 0x2104);

    var firstDow = (new Date(viewY, viewM, 1)).getDay();
    var dim = daysInMonth(viewY, viewM + 1);
    var todayY = now.y, todayM = now.mo - 1, todayD = now.d;

    for (var d = 1; d <= dim; d++) {
        var idx = firstDow + (d - 1);
        var col = idx % 7, row = Math.floor(idx / 7);
        var x = 14 + col * 43, y = 46 + row * 21;
        var isToday = isSet && viewY === todayY && viewM === todayM && d === todayD;
        if (isToday) display.fillRect(x - 4, y - 3, 34, 18, 0x07E0);
        display.setText(x, y, p2(d), isToday ? 0x0000 : 0xFFFF);
    }

    // clock footer
    if (isSet) {
        display.setTextSize(2);
        display.setText(10, 182, p2(now.h) + ":" + p2(now.mi) + ":" + p2(now.s), 0x07E0);
        display.setTextSize(1);
        display.setText(150, 188, viewY + "-" + p2(viewM + 1) + "-" + p2(now.d), 0x7BEF);
    } else {
        display.setText(10, 182, "clock not set", 0xF800);
        display.setText(10, 200, "A: set manually", 0xFFE0);
    }

    if (nowMs < syncMsgUntil) {
        display.setText(10, 214, syncMsg, 0x07E0);
    } else {
        var w = "none";
        try { w = wifi.status().state; } catch (e) {}
        display.setText(10, 214,
            "A: " + (w === "connected" ? "NTP sync" : "set time") +
            "   B/C: month   wifi:" + w, 0x39E7);
    }
    display.flush();
}

m5stack.setLoop(loop);
console.log("calendar demo started");