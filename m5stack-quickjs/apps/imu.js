// imu.js — 6-axis IMU: tilt the Fire to steer the ball
// Sensor: SH200Q @0x6C on this unit (MPU6886/MPU6050 also supported).
//
// Buttons:  A = ZERO (tare): capture the current accel/gyro reading as the
//           offset, re-center the ball. Do this with the Fire FLAT and
//           still — it removes the sensor's resting offsets (this Fire's
//           SH200Q clone has a noticeable one).
//           hold B = menu
//
// If the ball steers the "wrong way" on your unit, flip the signs below.

var imuOk = false;
try { imuOk = imu.setup(); } catch (e) { imuOk = false; }

// Axis sign tuning (flip to -1 if inverted on your unit)
var SX = 1, SY = 1;

var ox = 0, oy = 0, oz = 0;         // accel tare (g)
var gxx = 0, gyy = 0, gzz = 0;      // gyro tare (dps)
var tareFlashUntil = 0;

var bx = 160, by = 110, vx = 0, vy = 0;
var last = m5stack.millis();

function n2(v) { return (Math.round(v * 100) / 100).toString(); }

function loop() {
    var now = m5stack.millis();
    var dt = (now - last) / 1000;
    last = now;
    if (dt > 0.1) dt = 0.1;

    display.clear(0x0000);
    display.setText(10, 6, "IMU — tilt to steer", 0x07FF);
    display.drawLine(8, 22, 312, 22, 0x07FF);

    if (!imuOk) {
        display.setText(10, 60, "imu.setup() failed", 0xF800);
        display.flush();
        return;
    }

    if (buttons.wasPressed(0)) {                    // A = zero/tare
        var d0 = imu.read();
        ox = d0.ax; oy = d0.ay; oz = d0.az;
        gxx = d0.gx; gyy = d0.gy; gzz = d0.gz;
        bx = 160; by = 110; vx = 0; vy = 0;         // re-center ball
        tareFlashUntil = now + 600;
        console.log("imu tare: a=", n2(ox), n2(oy), n2(oz),
                    " g=", n2(gxx), n2(gyy), n2(gzz));
    }

    var d = imu.read();
    var ax = (d.ax - ox) * SX;
    var ay = (d.ay - oy) * SY;
    var az = d.az - oz;
    var gx = d.gx - gxx, gy = d.gy - gyy, gz = d.gz - gzz;

    // Accelerometer drives the ball (tune 250 = sensitivity)
    vx += ax * 250 * dt;
    vy += ay * 250 * dt;
    vx *= 0.985;
    vy *= 0.985;
    bx += vx;
    by += vy;
    if (bx < 14)  { bx = 14;  vx = -vx * 0.7; }
    if (bx > 306) { bx = 306; vx = -vx * 0.7; }
    if (by < 36)  { by = 36;  vy = -vy * 0.7; }
    if (by > 176) { by = 176; vy = -vy * 0.7; }

    display.drawCircle(160, 106, 74, 0x2104);
    display.drawCircle(160, 106, 3, 0x2104);        // center mark
    display.fillCircle(Math.round(bx), Math.round(by), 9, 0x07E0);

    display.setText(10, 190, "a: " + n2(ax) + " " + n2(ay) + " " + n2(az) + " g", 0xFFFF);
    display.setText(10, 206, "g: " + n2(gx) + " " + n2(gy) + " " + n2(gz) + " dps", 0x7BEF);
    display.setText(10, 222, "t: " + n2(d.temp) + " C", 0x7BEF);

    if (now < tareFlashUntil) {
        display.setText(190, 222, "ZEROED", 0x07E0);
    } else {
        display.setText(150, 222, "A:zero", 0xFFE0);
    }
    display.flush();
}

m5stack.setLoop(loop);
console.log("imu demo started");