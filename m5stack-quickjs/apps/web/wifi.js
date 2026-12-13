// wifi.js — Wi-Fi station scan (coexists with the transfer AP)
// Shows scan results; wifi.connect("ssid","pass") from a script connects.

var scanning = false;
var aps = null;

try {
    wifi.startScan();
    scanning = true;
} catch (e) {
    aps = [];
    scanning = false;
}

function loop() {
    if (scanning && !wifi.scanBusy()) {
        scanning = false;
        aps = wifi.scanResults();
    }

    display.clear(0x0000);
    display.setText(10, 6, "Wi-Fi scan (STA+AP mode)", 0x07FF);
    display.drawLine(8, 22, 312, 22, 0x07FF);

    var st = wifi.status();
    display.setText(10, 32, "state: " + st.state + (st.ip ? ("  ip: " + st.ip) : ""), 0xFFFF);

    if (scanning) {
        display.setText(10, 80, "Scanning...", 0xFFE0);
    } else if (aps) {
        display.setText(10, 54, aps.length + " network(s):", 0x07E0);
        for (var i = 0; i < aps.length && i < 6; i++) {
            var ssid = aps[i].ssid;
            if (ssid.length > 22) ssid = ssid.substring(0, 21) + ".";
            display.setText(16, 74 + i * 21, ssid + "  " + aps[i].rssi + "dBm", 0xFFFF);
        }
    }
    display.setText(10, 214, "Hold B = menu", 0x7BEF);
    display.flush();
}

m5stack.setLoop(loop);
console.log("wifi demo started");
