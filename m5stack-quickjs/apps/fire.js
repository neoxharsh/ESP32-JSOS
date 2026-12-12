// fire.js — classic "doom fire" heat simulation (80x60, 4px pixels)
//
// Buttons:  A = gust of wind (random heat burst)   hold B = menu
//
// The bottom row is the fire source; heat rises and diffuses sideways with
// random cooling each frame. Pure JS on a Uint8Array — also a nice
// CPU-side benchmark (no I2C/SPI in the hot loop except the final blit).

var W = 80, H = 60, CW = 4;
var heat = new Uint8Array(W * H);
var last = 0;

// 16-step fire palette (RGB565): black -> red -> orange -> yellow -> white
var PAL = [0x0000, 0x4000, 0x8000, 0xC000, 0xF000, 0xF800, 0xF800, 0xFC00,
           0xFC00, 0xFE00, 0xFE00, 0xFF00, 0xFF00, 0xFF20, 0xFF60, 0xFFA0];

function frame() {
    // cool + rise: each cell takes the average of the three cells below it
    for (var y = 0; y < H - 1; y++) {
        var ro = y * W, rb = (y + 1) * W;
        for (var x = 0; x < W; x++) {
            var xl = x > 0 ? x - 1 : W - 1;       // wrap edges
            var xr = x < W - 1 ? x + 1 : 0;
            var avg = (heat[rb + xl] + heat[rb + x] + heat[rb + xr]) / 3;
            var v = avg - (Math.random() * 2.2) - 0.6;
            heat[ro + x] = v > 0 ? (v > 255 ? 255 : v) : 0;
        }
    }
    // fire source row
    var bot = (H - 1) * W;
    for (var x = 0; x < W; x++) {
        heat[bot + x] = 200 + Math.floor(Math.random() * 56);
    }
}

function gust() {
    for (var k = 0; k < 250; k++) {
        var x = Math.floor(Math.random() * W);
        var y = H - 2 - Math.floor(Math.random() * 8);
        heat[y * W + x] = 255;
    }
}

function draw() {
    for (var y = 0; y < H; y++) {
        var ro = y * W;
        for (var x = 0; x < W; x++) {
            var h = heat[ro + x];
            if (h > 8) {
                display.fillRect(x * CW, y * CW, CW, CW, PAL[h >> 4]);
            }
        }
    }
}

function loop() {
    var now = m5stack.millis();
    if (buttons.wasPressed(0)) gust();

    if (now - last >= 50) {          // ~20 sim frames per second
        last = now;
        frame();
        display.clear(0x0000);
        draw();
        display.setText(2, 228, "fire — A: gust", 0x39E7);
        display.flush();
    }
}

m5stack.setLoop(loop);
console.log("fire started");