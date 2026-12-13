// cube3d.js — 3D wireframe viewer using ES module imports ("math", "ui")
import { rotX, rotY, rotZ, project3D } from "math";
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

var si = 0, ax = 0.4, ay = 0.2, az = 0, spin = true, frames = 0;

m5stack.setLoop(function () {
    if (buttons.wasPressed(buttons.keys.KEY_A)) si = (si + 1) % SHAPES.length;
    if (buttons.wasPressed(buttons.keys.KEY_B)) spin = !spin;
    if (buttons.isPressed(buttons.keys.KEY_C)) ay += 0.09;

    if (spin) {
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
    drawHeader("3D MODULE DEMO: " + sh.name, spin ? "SPIN" : "PAUSE");

    for (var j = 0; j < sh.e.length; j++) {
        var a = pts[sh.e[j][0]], b = pts[sh.e[j][1]];
        display.drawLine(a[0], a[1], b[0], b[1], sh.color);
    }
    for (var k = 0; k < pts.length; k++) {
        display.fillCircle(pts[k][0], pts[k][1], 3, display.WHITE);
    }

    drawFooter("A:Shape  B:Spin(hold=exit)  C:FastTurn");
    display.flush();
    frames++;
});

console.log("cube3d started (imported math + ui)");
