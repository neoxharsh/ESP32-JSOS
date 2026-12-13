// M5Stack QuickJS - Bouncing Ball Demo
// This file goes to /storage/main.js

console.log("M5Stack QuickJS OS booting...");
console.log("Display size:", display.width, "x", display.height);

var x = 160, y = 120;
var dx = 3, dy = 2;
var radius = 8;
var colors = [0xF800, 0x07E0, 0x001F, 0xFFE0, 0x7B04]; // Red, Green, Blue, Yellow, Magenta
var ci = 0;
var frames = 0;
var borderWidth = 2;

function drawBorder() {
    var color = 0x07FF; // Cyan
    // Top
    display.fillRect(0, 0, display.width, borderWidth, color);
    // Bottom
    display.fillRect(0, display.height - borderWidth, display.width, borderWidth, color);
    // Left
    display.fillRect(0, 0, borderWidth, display.height, color);
    // Right
    display.fillRect(display.width - borderWidth, 0, borderWidth, display.height, color);
}

function loop() {
    display.clear(0x0000);

    drawBorder();

    // Update ball position
    x += dx;
    y += dy;

    // Bounce off borders
    if (x - radius < borderWidth || x + radius > display.width - borderWidth) {
        dx = -dx;
        ci = (ci + 1) % colors.length;
    }
    if (y - radius < borderWidth || y + radius > display.height - borderWidth) {
        dy = -dy;
        ci = (ci + 1) % colors.length;
    }

    // Draw ball
    display.fillCircle(x, y, radius, colors[ci]);

    display.flush();

    frames++;
    if (frames === 1) console.log("First frame drawn + flushed OK");
    if (frames % 300 === 0) console.log("Frames rendered:", frames);
}

m5stack.setLoop(loop);
console.log("Loop registered - running");
