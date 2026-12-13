// netclock.js — NTP-synchronized clock
//
// Buttons:  A = NTP sync (needs Wi-Fi STA connected)
//           B/C = timezone hours -/+ (re-renders the clock)
//           hold B = menu
//
// The Fire has no RTC battery: the clock is 0 after every power cycle.
// Set wifi.json (web file manager) so the device auto-connects at boot,
// then this app can sync on every launch.

var MONTHS = ["Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"];
var DAYS = ["Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"];
var syncMsg = "";
var syncUntil = 0;

function p2(n) { return (n < 10 ? "0" : "") + n; }

function tzLabel(min) {
    var sign = min < 0 ? "-" : "+";
    var a = Math.abs(min);
    return "UTC" + sign + Math.floor(a / 60) + ":" + p2(a % 60);
}

function doSync() {
    var w = "none";
    try { w = wifi.status().state; } catch (e) {}
    if (w !== "connected") {
        syncMsg = "Wi-Fi not connected — set wifi.json";
        syncUntil = m5stack.millis() + 3000;
        return;
    }
    syncMsg = "syncing...";
    syncUntil = m5stack.millis() + 8000;
    var r = time.sync();            // blocking, up to ~3 s
    if (r.ok) {
        syncMsg = "NTP OK!";
    } else {
        syncMsg = "failed: " + (r.error || "?");
    }
}

function loop() {
    var nowMs = m5stack.millis();

    if (buttons.wasPressed(0)) doSync();
    if (buttons.wasPressed(1)) time.tz(time.tz() - 30);
    if (buttons.wasPressed(2)) time.tz(time.tz() + 30);

    var now = time.now();
    var set = now.y >= 2023;

    display.clear(0x0000);
    display.setText(10, 6, "NTP Clock", 0x07FF);
    display.drawLine(8, 22, 312, 22, 0x07FF);

    if (!set) {
        display.setText(30, 80, "clock not set", 0xF800);
        display.setText(20, 100, "A: sync via NTP", 0xFFE0);
        display.setText(20, 118, "(Wi-Fi must be connected)", 0x7BEF);
    } else {
        display.setTextSize(3);
        display.setText(40, 44, p2(now.h) + ":" + p2(now.mi), 0x07E0);
        display.setTextSize(1);
        display.setText(230, 60, p2(now.s), 0x07E0);

        display.setText(40, 96, DAYS[now.wd], 0xFFFF);
        display.setText(40, 114, now.d + " " + MONTHS[now.mo - 1] + " " + now.y, 0xFFFF);

        var tz = time.tz();
        display.setText(40, 140, tzLabel(tz) + "  (B/C ±30m)", 0x7BEF);
    }

    var w = { state: "?", ip: "" };
    try { w = wifi.status(); } catch (e) {}
    display.setText(10, 170, "wifi: " + w.state + (w.ip ? "  " + w.ip : ""), 
                    w.state === "connected" ? 0x07E0 : 0x7BEF);

    if (nowMs < syncUntil) {
        display.setText(10, 196, syncMsg, syncMsg.indexOf("OK") >= 0 ? 0x07E0 : 0xFFE0);
    } else {
        display.setText(10, 196, "A: sync now", 0x39E7);
    }
    display.setText(10, 226, "hold B: menu", 0x7BEF);
    display.flush();
}

m5stack.setLoop(loop);
console.log("netclock started");