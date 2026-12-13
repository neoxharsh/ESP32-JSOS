// wifiscan.js — Wi-Fi visualizer: signal bars + connect
//
// Buttons:  B/C = move selection (incl. "rescan" row)
//           A    = connect to selected open network / disconnect from the
//                  current one / rescan
//           hold B = menu
//
// Secured networks can't be joined from here (no password entry with 3
// buttons) — set wifi.json in the web file manager for those; the device
// then auto-connects at every boot.

var scanning = false;
var aps = null;
var sel = 0;
var lastScan = 0;

function startScan() {
    try {
        wifi.startScan();
        scanning = true;
        aps = null;
    } catch (e) { aps = []; }
}
startScan();

function authName(a) {
    // wifi_ap_record authmode: 0=open, 1=WEP, 2=WPA PSK, 3=11i, 4=WPA2, 5..=WPA3
    return (a === 0 || a === undefined) ? "open" : "sec";
}

function loop() {
    var now = m5stack.millis();

    if (scanning && !wifi.scanBusy()) {
        scanning = false;
        aps = wifi.scanResults() || [];
        lastScan = now;
        if (sel >= aps.length + 1) sel = 0;
    }

    if (buttons.wasPressed(1)) sel = (sel === 0) ? aps.length : sel - 1;   // B: up (wrap to rescan)
    if (buttons.wasPressed(2)) sel = (sel + 1) % (aps.length + 1);         // C: down
    if (buttons.wasPressed(0)) {                                           // A: act
        if (sel === aps.length) {
            startScan();                                     // rescan row
        } else if (aps && aps[sel]) {
            var ap = aps[sel];
            var st = wifi.status();
            if (st.ssid === ap.ssid) {
                wifi.disconnect();
            } else if (ap.auth === 0) {
                wifi.connect(ap.ssid);
            }
        }
    }

    // auto-rescan every 20 s
    if (!scanning && aps && now - lastScan > 20000) startScan();

    display.clear(0x0000);
    display.setTextSize(1);
    display.setText(10, 4, "Wi-Fi scan", 0x07FF);
    var st = wifi.status();
    display.setText(120, 4, st.state + (st.ip ? " " + st.ip : ""),
                    st.state === "connected" ? 0x07E0 : 0x7BEF);
    display.drawLine(8, 18, 312, 18, 0x07FF);

    if (scanning) {
        display.setText(16, 100, "scanning...", 0xFFE0);
        display.flush();
        return;
    }
    if (!aps) { display.flush(); return; }

    var shown = Math.min(aps.length, 6);
    for (var i = 0; i < shown; i++) {
        var ap = aps[i];
        var y = 24 + i * 26;
        var focused = (i === sel);
        if (focused) display.fillRect(10, y - 2, 300, 24, 0x1082);

        // signal bars: rssi -30 (excellent) .. -90 (weak) -> 0..4 bars
        var q = Math.round((-30 - ap.rssi) / 15);   // 0..4
        if (q < 0) q = 0; if (q > 4) q = 4;
        for (var b = 0; b < 4; b++) {
            var on = b < q;
            display.fillRect(16 + b * 6, y + 16 - b * 4, 4, 4 + b * 4,
                            on ? (focused ? 0x07E0 : 0x07FF) : 0x2925);
        }
        var ssid = ap.ssid;
        if (ssid.length > 24) ssid = ssid.substring(0, 23) + ".";
        if (!ssid) ssid = "(hidden)";
        display.setText(46, y + 2, ssid, focused ? 0x07E0 : 0xFFFF);
        display.setText(250, y + 2, ap.rssi + "", 0x7BEF);
        display.setText(288, y + 2, authName(ap.auth) === "open" ? "" : "*", 0xFFE0);
    }

    // rescan row
    var ry = 24 + shown * 26;
    if (sel === shown) display.fillRect(10, ry - 2, 300, 20, 0x1082);
    display.setText(16, ry, "[rescan]", sel === shown ? 0x07E0 : 0x7BEF);
    display.setText(150, ry, "(" + aps.length + " APs, " + Math.round((now - lastScan) / 1000) + "s ago)", 0x39E7);

    display.setText(10, 226, "B/C move  A act  * = secured", 0x39E7);
    display.flush();
}

m5stack.setLoop(loop);
console.log("wifiscan started");