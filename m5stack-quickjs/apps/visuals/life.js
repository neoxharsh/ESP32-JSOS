// life.js — Conway's Game of Life (80x60 grid, 4px cells, wrapping edges)
//
// Buttons:  A = new soup (random + gliders)   B = slower   C = faster
//           (hold B 1s still returns to the menu — shell behavior)
//
// Cells color by age: fresh = bright green, older = teal/blue/white.

var W = 80, H = 60, CW = 4;              // grid + cell size (px)
var cur = new Uint8Array(W * H);         // 0/1
var age = new Uint8Array(W * H);         // 0..15
var nxt = new Uint8Array(W * H);
var nage = new Uint8Array(W * H);
var stepMs = 120;
var lastStep = 0;
var pop = 0;
var gen = 0;

function glider(x, y) {
    // Canonical glider (travels down-right), clipped to the grid.
    var cells = [[1,0],[2,1],[0,2],[1,2],[2,2]];
    for (var c of cells) {
        var xx = (x + c[0]) % W, yy = (y + c[1]) % H;
        cur[yy * W + xx] = 1;
        age[yy * W + xx] = 1;
    }
}

function seed() {
    cur.fill(0); age.fill(0);
    for (var i = 0; i < W * H; i++) {
        if (Math.random() < 0.22) { cur[i] = 1; age[i] = 1; }
    }
    for (var k = 0; k < 5; k++) {
        glider(4 + k * 15, 3 + (k % 2) * 40);
    }
    gen = 0;
}
seed();

function step() {
    pop = 0;
    for (var y = 0; y < H; y++) {
        var yu = (y + H - 1) % H, yd = (y + 1) % H;
        var ro = y * W, ru = yu * W, rd = yd * W;
        for (var x = 0; x < W; x++) {
            var xl = (x + W - 1) % W, xr = (x + 1) % W;
            var n = cur[ru + xl] + cur[ru + x] + cur[ru + xr] +
                    cur[ro + xl]                 + cur[ro + xr] +
                    cur[rd + xl] + cur[rd + x] + cur[rd + xr];
            var i = ro + x;
            if (cur[i]) {
                if (n === 2 || n === 3) {
                    nxt[i] = 1;
                    nage[i] = age[i] < 15 ? age[i] + 1 : 15;
                } else { nxt[i] = 0; nage[i] = 0; }
            } else {
                if (n === 3) { nxt[i] = 1; nage[i] = 1; }
                else { nxt[i] = 0; nage[i] = 0; }
            }
            if (nxt[i]) pop++;
        }
    }
    var t;
    t = cur; cur = nxt; nxt = t;
    t = age; age = nage; nage = t;
    gen++;
}

var AGE_COLORS = [0, 0x07E0, 0x07E0, 0x2FE0, 0x2FE0, 0x3ECC, 0x3ECC, 0x1DEB,
                  0x1DEB, 0x07FF, 0x07FF, 0x05BF, 0x05BF, 0x9AFC, 0x9AFC, 0xF81F];

function draw() {
    display.clear(0x0000);
    for (var y = 0; y < H; y++) {
        for (var x = 0; x < W; x++) {
            var a = age[y * W + x];
            if (a > 0) display.fillRect(x * CW, y * CW, CW, CW, AGE_COLORS[a]);
        }
    }
}

function loop() {
    var now = m5stack.millis();

    if (buttons.wasPressed(0)) { seed(); draw(); }
    if (buttons.wasPressed(1)) { stepMs += 40; if (stepMs > 800) stepMs = 800; }
    if (buttons.wasPressed(2)) { stepMs -= 40; if (stepMs < 40) stepMs = 40; }

    if (now - lastStep >= stepMs) {
        lastStep = now;
        step();
        draw();
        display.setText(2, 228, "gen " + gen + "  pop " + pop + "  " + stepMs + "ms", 0x39E7);
        display.flush();
    }
}

m5stack.setLoop(loop);
console.log("life started — A: reseed, B/C: speed");