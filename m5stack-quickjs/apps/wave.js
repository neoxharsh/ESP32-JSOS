// wave.js - Animated sine wave
var phase = 0;

function loop() {
    display.clear(0x0000);

    for (var x = 0; x < 320; x++) {
        var y = 120 + Math.sin((x + phase) * 0.05) * 60;
        display.drawLine(x, 0, x, y | 0, 0x07E0);
    }

    phase += 2;
    if (phase > 360) phase -= 360;

    display.flush();
}

m5stack.setLoop(loop);
