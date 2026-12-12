// i2c.js — I2C bus scanner demo
// Scans the Fire's internal bus (SDA21/SCL22) and lists acknowledged
// addresses with known onboard chip names.

var names = {
    16:  "BMM150 magnetometer",   // 0x10
    108: "SH200Q IMU",            // 0x6C (MPU6886 would be 0x68=104)
    117: "IP5306 power mgmt"      // 0x75
};

var devices = null;
try { devices = i2c.scan(); } catch (e) { devices = []; }

function loop() {
    display.clear(0x0000);
    display.setText(10, 8, "I2C Scanner (SDA21 / SCL22)", 0x07FF);
    display.drawLine(8, 24, 312, 24, 0x07FF);

    if (!devices || devices.length === 0) {
        display.setText(10, 60, "No devices found", 0xF800);
    } else {
        display.setText(10, 36, devices.length + " device(s) found:", 0x07E0);
        for (var i = 0; i < devices.length && i < 7; i++) {
            var a = devices[i];
            var hex = "0x" + (a < 16 ? "0" : "") + a.toString(16);
            var nm = names[a] || "unknown";
            display.setText(20, 58 + i * 21, hex + "  " + nm, 0xFFFF);
        }
    }
    display.setText(10, 214, "Hold B = menu", 0x7BEF);
    display.flush();
}

m5stack.setLoop(loop);
console.log("i2c demo started");
