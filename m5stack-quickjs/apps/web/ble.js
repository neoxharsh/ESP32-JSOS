// ble.js — Bluetooth LE scan (NimBLE; stack starts on demand)
// Scans for 6 seconds and lists nearby BLE devices.

var started = false;
var devices = null;

function loop() {
    if (!started) {
        started = true;
        try {
            ble.init();
            ble.startScan(6000);
        } catch (e) {
            devices = [];
        }
    }

    if (devices === null && started && ble.ready() && !ble.scanBusy()) {
        devices = ble.scanResults() || [];
    }

    display.clear(0x0000);
    display.setText(10, 6, "Bluetooth LE scan", 0x07FF);
    display.drawLine(8, 22, 312, 22, 0x07FF);
    display.setText(10, 32, "status: " + ble.status().state, 0xFFFF);

    if (devices === null) {
        display.setText(10, 80, "Scanning (6s)...", 0xFFE0);
    } else {
        display.setText(10, 54, devices.length + " device(s):", 0x07E0);
        for (var i = 0; i < devices.length && i < 6; i++) {
            var d = devices[i];
            var line = d.address + "  " + d.rssi;
            if (d.name) line += "  " + d.name;
            if (line.length > 30) line = line.substring(0, 29) + ".";
            display.setText(16, 74 + i * 21, line, 0xFFFF);
        }
    }
    display.setText(10, 214, "Hold B = menu", 0x7BEF);
    display.flush();
}

m5stack.setLoop(loop);
console.log("ble demo started");
