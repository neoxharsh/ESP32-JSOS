// triangle.js - Rotating triangle
var angle = 0;
var cx = 160, cy = 120, r = 50;

function loop() {
    display.clear(0x0000);

    var colors = [0xF800, 0x07E0, 0x001F];
    for (var i = 0; i < 3; i++) {
        var a = angle + (i * 120) * Math.PI / 180;
        var px = cx + r * Math.cos(a);
        var py = cy + r * Math.sin(a);
        display.fillCircle(px | 0, py | 0, 6, colors[i]);
    }

    // Draw connecting lines
    for (var i = 0; i < 3; i++) {
        var a1 = angle + (i * 120) * Math.PI / 180;
        var a2 = angle + ((i + 1) % 3 * 120) * Math.PI / 180;
        display.drawLine(
            (cx + r * Math.cos(a1)) | 0,
            (cy + r * Math.sin(a1)) | 0,
            (cx + r * Math.cos(a2)) | 0,
            (cy + r * Math.sin(a2)) | 0,
            0x07FF
        );
    }

    angle += 0.03;
    display.flush();
}

m5stack.setLoop(loop);
