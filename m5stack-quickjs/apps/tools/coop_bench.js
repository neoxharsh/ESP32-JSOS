// Visual Cooperative Multitasking Performance Benchmark
// Benchmarks m5stack.setLoop + setInterval + service.register concurrently.
// A: Cycle Load (Light/Med/Heavy)   B (hold 1s): Clean exit to menu   C: Reset stats

var LOAD_LEVELS = [
    { name: "LIGHT (3t)", count: 3,  interval: 40,  work: 10 },
    { name: "MED   (8t)", count: 8,  interval: 25,  work: 50 },
    { name: "HEAVY (16t)",count: 16, interval: 16,  work: 120 }
];

var loadIdx = 0;
var timerIds = [];

// Stats
var loopCount = 0, fps = 0, lastFpsMs = m5stack.millis();
var prevLoopMs = m5stack.millis();
var loopMaxDt = 0, loopCurDt = 0;

var timerTicks = 0, timerRate = 0;
var lastTimerMs = 0, timerMinDt = 9999, timerMaxDt = 0, timerSumDt = 0, timerSamples = 0;

var svcTicks = 0, svcRate = 0;
var lastSvcMs = 0, svcMinDt = 9999, svcMaxDt = 0;

var phaseX = 0;
var hist = new Uint8Array(300);
var histPos = 0;
var bHold = -1;
var lastDraw = 0;
var cleaned = false;

function busyWork(iters) {
    var s = 0;
    for (var i = 0; i < iters; i++) s += (i * 3) & 255;
    return s;
}

function clearTimers() {
    for (var i = 0; i < timerIds.length; i++) {
        clearInterval(timerIds[i]);
    }
    timerIds = [];
}

function resetStats() {
    loopMaxDt = 0;
    timerMinDt = 9999; timerMaxDt = 0; timerSumDt = 0; timerSamples = 0;
    svcMinDt = 9999; svcMaxDt = 0;
    for (var i = 0; i < hist.length; i++) hist[i] = 0;
}

function applyLoad(idx) {
    clearTimers();
    loadIdx = idx % LOAD_LEVELS.length;
    var cfg = LOAD_LEVELS[loadIdx];
    lastTimerMs = m5stack.millis();

    // Primary measured 40ms timer (lane 0)
    timerIds.push(setInterval(function () {
        var now = m5stack.millis();
        var dt = now - lastTimerMs;
        lastTimerMs = now;
        if (dt < timerMinDt) timerMinDt = dt;
        if (dt > timerMaxDt) timerMaxDt = dt;
        timerSumDt += dt;
        timerSamples++;
        timerTicks++;
        busyWork(cfg.work);
    }, cfg.interval));

    // Additional cooperative worker timers
    for (var i = 1; i < cfg.count; i++) {
        timerIds.push(setInterval(function () {
            timerTicks++;
            busyWork(cfg.work);
        }, cfg.interval + (i % 5) * 4));
    }
    resetStats();
}

function cleanup() {
    if (cleaned) return;
    cleaned = true;
    clearTimers();
    service.unregister("_coop_bench");
}

// Register cooperative background service (50 ms target)
lastSvcMs = m5stack.millis();
service.register("_coop_bench", function () {
    var now = m5stack.millis();
    var dt = now - lastSvcMs;
    lastSvcMs = now;
    if (dt < svcMinDt) svcMinDt = dt;
    if (dt > svcMaxDt) svcMaxDt = dt;
    svcTicks++;
}, 50);

applyLoad(0);

// Draw static chrome once
display.clear(0x0000);
display.setTextSize(2);
display.setText(8, 6, "COOP BENCH", 0x07FF);
display.drawLine(0, 28, 320, 28, 0x4208);
display.drawLine(0, 198, 320, 198, 0x4208);
display.setTextSize(2);
display.setText(22, 208, "LOAD", 0xFFE0);
display.setText(134, 208, "EXIT", 0xF800);
display.setText(234, 208, "RESET", 0x07E0);

function drawFrame() {
    var cfg = LOAD_LEVELS[loadIdx];

    // Header badge
    display.fillRect(150, 4, 168, 20, 0x0000);
    display.setTextSize(2);
    display.setText(152, 6, cfg.name, 0xFFE0);

    // 3 Cooperative Lanes
    display.fillRect(6, 32, 308, 102, 0x0000);
    display.setTextSize(1);

    // Lane 1: Loop
    display.setText(8, 34, "LOOP   " + fps + " fps   dt:" + loopCurDt + "ms (max " + loopMaxDt + "ms)", 0x07E0);
    display.fillRect(8, 46, 304, 10, 0x2104);
    display.fillRect(8 + phaseX, 46, 20, 10, 0x07E0);

    // Lane 2: Timers
    var avgT = timerSamples ? Math.round(timerSumDt / timerSamples) : 0;
    var tMin = timerMinDt === 9999 ? 0 : timerMinDt;
    display.setText(8, 64, "TIMERS " + timerRate + "/s  avg:" + avgT + "ms [" + tMin + ".." + timerMaxDt + "]", 0x07FF);
    display.fillRect(8, 76, 304, 10, 0x2104);
    var tx = (timerTicks * 9) % 284;
    display.fillRect(8 + tx, 76, 20, 10, 0x07FF);

    // Lane 3: Service
    var sMin = svcMinDt === 9999 ? 0 : svcMinDt;
    display.setText(8, 94, "SVC    " + svcRate + "/s  tgt:50ms [" + sMin + ".." + svcMaxDt + "]", 0xF81F);
    display.fillRect(8, 106, 304, 10, 0x2104);
    var sx = (svcTicks * 12) % 284;
    display.fillRect(8 + sx, 106, 20, 10, 0xF81F);

    display.setText(8, 122, "Frame dt graph (green<=20ms, yel<=40ms, red>40ms):", 0xBDF7);

    // Oscilloscope graph (10, 136, 300x56)
    display.fillRect(10, 136, 300, 56, 0x1082);
    display.drawLine(10, 172, 310, 172, 0x4208); // 20ms baseline
    for (var x = 0; x < 300; x++) {
        var idx = (histPos + x) % 300;
        var v = hist[idx];
        if (v > 0) {
            var h = v > 54 ? 54 : v;
            var col = v <= 20 ? 0x07E0 : (v <= 40 ? 0xFFE0 : 0xF800);
            display.drawLine(10 + x, 191, 10 + x, 191 - h, col);
        }
    }

    display.flush();
}

m5stack.setLoop(function () {
    var now = m5stack.millis();
    loopCurDt = now - prevLoopMs;
    prevLoopMs = now;
    if (loopCurDt > loopMaxDt) loopMaxDt = loopCurDt;

    hist[histPos] = loopCurDt > 255 ? 255 : loopCurDt;
    histPos = (histPos + 1) % 300;

    phaseX = (phaseX + 6) % 284;
    loopCount++;

    if (now - lastFpsMs >= 1000) {
        fps = Math.round(loopCount * 1000 / (now - lastFpsMs));
        timerRate = Math.round(timerTicks * 1000 / (now - lastFpsMs));
        svcRate = Math.round(svcTicks * 1000 / (now - lastFpsMs));
        loopCount = 0;
        timerTicks = 0;
        svcTicks = 0;
        lastFpsMs = now;
    }

    if (buttons.isPressed(1)) {
        if (bHold < 0) bHold = now;
        else if (now - bHold >= 850) cleanup();
    } else {
        bHold = -1;
    }

    if (buttons.wasPressed(0)) applyLoad(loadIdx + 1);
    if (buttons.wasPressed(2)) resetStats();

    if (now - lastDraw >= 100) {
        lastDraw = now;
        drawFrame();
    }
});
