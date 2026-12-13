// cube3d.js — 3D wireframe viewer driven by IMU + Magnetometer or auto-spin
import { rotX, rotY, rotZ, project3D, lerp, rad2deg } from "math";
import { drawHeader, drawFooter } from "ui";

var SHAPES = [
    {
        name: "CUBE",
        color: display.CYAN,
        v: [[-1,-1,-1],[1,-1,-1],[1,1,-1],[-1,1,-1],[-1,-1,1],[1,-1,1],[1,1,1],[-1,1,1]],
        e: [[0,1],[1,2],[2,3],[3,0],[4,5],[5,6],[6,7],[7,4],[0,4],[1,5],[2,6],[3,7]]
    },
    {
        name: "OCTAHEDRON",
        color: display.YELLOW,
        v: [[1.3,0,0],[-1.3,0,0],[0,1.3,0],[0,-1.3,0],[0,0,1.3],[0,0,-1.3]],
        e: [[0,2],[0,3],[0,4],[0,5],[1,2],[1,3],[1,4],[1,5],[2,4],[4,3],[3,5],[5,2]]
    },
    {
        name: "PYRAMID",
        color: display.GREEN,
        v: [[0,1.2,0],[-1,-1,-1],[1,-1,-1],[1,-1,1],[-1,-1,1]],
        e: [[0,1],[0,2],[0,3],[0,4],[1,2],[2,3],[3,4],[4,1]]
    }
];

var imuOk = false, magOk = false;
try { imuOk = imu.setup(); } catch (e) { imuOk = false; }
try { magOk = mag.setup(); } catch (e) { magOk = false; }

var mode = imuOk ? 0 : 1; // 0=IMU+MAG, 1=SPIN, 2=PAUSE
var si = 0, ax = 0.4, ay = 0.2, az = 0;
var pitch0 = 0, roll0 = 0, yaw0 = 0;
var mx0 = 0, my0 = 0, tareUntil = 0;
var lastMs = m5stack.millis();

function wrapPi(a) {
    while (a > Math.PI) a -= 2 * Math.PI;
    while (a < -Math.PI) a += 2 * Math.PI;
    return a;
}

function tareSensors() {
    if (imuOk) {
        var d = imu.read();
        pitch0 = Math.atan2(d.ay, Math.sqrt(d.ax * d.ax + d.az * d.az));
        roll0 = Math.atan2(-d.ax, d.az);
    }
    if (magOk) {
        var m = mag.read();
        // Zero heading baseline relative to current field vector; note BMM150 hard-iron bias
        yaw0 = Math.atan2(m.y - my0, m.x - mx0);
    }
    ax = 0; ay = 0; az = 0;
    tareUntil = m5stack.millis() + 700;
}

if (imuOk || magOk) tareSensors();

m5stack.setLoop(function () {
    var now = m5stack.millis();
    var dt = (now - lastMs) / 1000;
    lastMs = now;
    if (dt > 0.1) dt = 0.1;

    if (buttons.wasPressed(buttons.keys.KEY_A)) si = (si + 1) % SHAPES.length;
    if (buttons.wasPressed(buttons.keys.KEY_B)) mode = imuOk ? ((mode + 1) % 3) : (mode === 1 ? 2 : 1);
    if (buttons.wasPressed(buttons.keys.KEY_C)) {
        if (mode === 0) tareSensors();
        else ay += crypto.randomFloat(0.6, 1.4);
    }

    if (mode === 0 && imuOk) {
        var d = imu.read();
        var tPitch = Math.atan2(d.ay, Math.sqrt(d.ax * d.ax + d.az * d.az)) - pitch0;
        var tRoll = wrapPi(Math.atan2(-d.ax, d.az) - roll0);
        ax = lerp(ax, tPitch, 0.25);
        az = wrapPi(az + wrapPi(tRoll - az) * 0.25);

        if (magOk) {
            var m = mag.read();
            var tYaw = wrapPi(Math.atan2(m.y - my0, m.x - mx0) - yaw0);
            var dy = wrapPi(tYaw - ay);
            ay = wrapPi(ay + dy * 0.18);
        } else {
            ay = wrapPi(ay - d.gz * 0.01745329 * dt);
        }
    } else if (mode === 1) {
        ax += 0.025;
        ay += 0.038;
        az += 0.014;
    }

    var sh = SHAPES[si];
    var pts = [];
    for (var i = 0; i < sh.v.length; i++) {
        var p = rotZ(rotY(rotX(sh.v[i], ax), ay), az);
        pts.push(project3D(p, 160, 122, 230, 3.6));
    }

    display.clear(display.BLACK);
    var mLabel = mode === 0 ? (magOk ? "IMU+MAG" : "IMU") : (mode === 1 ? "SPIN" : "PAUSE");
    drawHeader("3D " + sh.name, mLabel);

    for (var j = 0; j < sh.e.length; j++) {
        var a = pts[sh.e[j][0]], b = pts[sh.e[j][1]];
        display.drawLine(a[0], a[1], b[0], b[1], sh.color);
    }
    for (var k = 0; k < pts.length; k++) {
        display.fillCircle(pts[k][0], pts[k][1], 3, display.WHITE);
    }

    display.setTextSize(1);
    var info = "P:" + Math.round(rad2deg(ax)) + " Y:" + Math.round(rad2deg(ay)) + " R:" + Math.round(rad2deg(az));
    display.setText(8, 28, now < tareUntil ? "ZEROED!" : info, now < tareUntil ? display.GREEN : 0x8410);

    drawFooter(mode === 0 ? "A:Shape B:Mode(hold=exit) C:Zero" : "A:Shape B:Mode(hold=exit) C:Kick");
    display.flush();
});

console.log("cube3d started (imu=" + imuOk + ", mag=" + magOk + ")");
