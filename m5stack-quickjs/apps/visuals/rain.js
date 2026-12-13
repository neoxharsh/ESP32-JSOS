// rain.js — falling rain (toggleable to snow)
//
// Buttons:  A = toggle rain/snow   hold B = menu
//
// A simple particle system: each drop has x, y, speed, length. Rain falls
// straight and fast (drawn as short lines with splashes at the bottom);
// snow drifts slowly with a gentle sway and lands as dots.

var N = 70;
var px = [], py = [], pv = [], plen = [], psway = [];
var mode = 0;            // 0 = rain, 1 = snow
var MODE_NAMES = ["rain", "snow"];
var splashes = [];       // {x, y, life}

for (var i = 0; i < N; i++) {
    px.push(Math.random() * 320);
    py.push(Math.random() * 240);
    pv.push(0);
    plen.push(0);
    psway.push(Math.random() * 6.28);
}

function resetDrop(i, top) {
    px[i] = Math.random() * 320;
    py[i] = top ? (-10 - Math.random() * 40) : Math.random() * 240;
    if (mode === 0) {
        pv[i] = 4 + Math.random() * 5;        // rain: fast
        plen[i] = 6 + Math.floor(Math.random() * 6);
    } else {
        pv[i] = 0.6 + Math.random() * 0.9;    // snow: slow
        plen[i] = 2;
    }
    psway[i] = Math.random() * 6.28;
}
for (var i = 0; i < N; i++) resetDrop(i, false);

var last = m5stack.millis();

function loop() {
    var now = m5stack.millis();
    var dt = Math.min((now - last) / 16.7, 3);   // normalize to ~60fps units
    last = now;

    if (buttons.wasPressed(0)) {
        mode = 1 - mode;
        for (var i = 0; i < N; i++) resetDrop(i, true);
        splashes = [];
        console.log("precip mode:", MODE_NAMES[mode]);
    }

    display.clear(0x0000);

    // ground line
    display.drawLine(0, 228, 320, 228, 0x2104);

    for (var i = 0; i < N; i++) {
        if (mode === 0) {
            py[i] += pv[i] * dt;
            if (py[i] >= 228) {
                splashes.push({ x: px[i], y: 228, life: 6 });
                resetDrop(i, true);
                continue;
            }
            display.drawLine(Math.round(px[i]), Math.round(py[i] - plen[i]),
                             Math.round(px[i]), Math.round(py[i]), 0x04DF);
        } else {
            psway[i] += 0.03 * dt;
            py[i] += pv[i] * dt;
            px[i] += Math.sin(psway[i]) * 0.4 * dt;
            if (py[i] >= 228) { resetDrop(i, true); continue; }
            display.fillCircle(Math.round(px[i]), Math.round(py[i]), 1, 0xFFFF);
        }
    }

    // splashes (rain only)
    for (var s = splashes.length - 1; s >= 0; s--) {
        var sp = splashes[s];
        sp.life -= dt;
        if (sp.life <= 0) { splashes.splice(s, 1); continue; }
        var w = Math.round((6 - sp.life) * 2);
        display.drawLine(Math.round(sp.x - w), sp.y, Math.round(sp.x + w), sp.y, 0x04DF);
    }

    display.setText(8, 6, MODE_NAMES[mode] + "   A: toggle", 0x7BEF);
    display.flush();
}

m5stack.setLoop(loop);
console.log("rain started — A toggles snow");