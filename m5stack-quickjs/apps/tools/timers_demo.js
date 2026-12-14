// Non-blocking JS Timers Demo (/storage/apps/tools/timers_demo.js)
// Demonstrates setInterval, setTimeout, clearInterval, clearTimeout
// A: Start/Pause stopwatch   B: Hold 1s = menu   C: Schedule 2s one-shot alert

var ticks = 0;
var timerId = null;
var timeoutId = null;
var alertText = "Press C for 2s one-shot alert";
var alertCol = 0xBDF7;
var dirty = true;

function startTicker() {
    if (timerId !== null) return;
    timerId = setInterval(function () {
        ticks++;
        dirty = true;
    }, 100);
}

function stopTicker() {
    if (timerId !== null) {
        clearInterval(timerId);
        timerId = null;
        dirty = true;
    }
}

startTicker();

function draw() {
    display.clear(0x0000);
    display.setTextSize(2);
    display.setText(10, 8, "TIMERS DEMO", 0x07FF);
    display.setText(195, 8, timerId ? "RUN" : "PAUSE", timerId ? 0x07E0 : 0xFD20);
    display.drawLine(0, 32, 320, 32, 0x4208);

    var sec = (ticks / 10).toFixed(1);
    display.setTextSize(4);
    display.setText(80, 68, sec + " s", 0xFFFF);

    display.setTextSize(1);
    display.setText(16, 136, alertText, alertCol);

    display.drawLine(0, 200, 320, 200, 0x4208);
    display.setTextSize(2);
    display.setText(18, 210, timerId ? "PAUSE" : "START", 0x07E0);
    display.setText(134, 210, "EXIT", 0xFFE0);
    display.setText(238, 210, "2s MSG", 0x07FF);
    display.flush();
}

var bHold = -1;
m5stack.setLoop(function () {
    if (buttons.isPressed(1)) {
        if (bHold < 0) bHold = m5stack.millis();
        else if (m5stack.millis() - bHold >= 850) {
            stopTicker();
            if (timeoutId !== null) { clearTimeout(timeoutId); timeoutId = null; }
        }
    } else {
        bHold = -1;
    }

    if (buttons.wasPressed(0)) {
        if (timerId !== null) stopTicker();
        else startTicker();
    }
    if (buttons.wasPressed(2)) {
        if (timeoutId !== null) clearTimeout(timeoutId);
        alertText = "Scheduled setTimeout(2000ms)...";
        alertCol = 0xFFE0;
        dirty = true;
        timeoutId = setTimeout(function (tag) {
            timeoutId = null;
            alertText = "Fired: " + tag + " at " + m5stack.millis() + "ms!";
            alertCol = 0x07E0;
            dirty = true;
        }, 2000, "setTimeout OK");
    }

    if (dirty) {
        dirty = false;
        draw();
    }
});
