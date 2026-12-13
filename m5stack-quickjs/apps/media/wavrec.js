// wavrec.js — WAV recorder + player (mic on GPIO34 -> /storage/record.wav)
//
// Records 8-bit PCM mono @ 11025 Hz (30 s max ≈ 330 KB) with a live level
// meter, then plays it back through the speaker DAC.
// Gain: shift=4 default. If your recordings are too quiet/loud, adjust
// the shift argument in recordStart (0..8, lower = louder).
//
// Buttons: A = start/stop recording   C = play/stop   hold B = menu

var REC_FILE = "record.wav";
var RATE = 11025;
var MAX_SEC = 30;
var SHIFT = 4;

var state = "idle";   // idle | rec | play
var recStart = 0;

function loop() {
    var now = m5stack.millis();

    // --- buttons ---
    if (buttons.wasPressed(0)) {                 // A: record toggle
        if (state === "rec") {
            audio.recordStop();
            state = "idle";
        } else {
            audio.stop();
            if (audio.recordStart(REC_FILE, RATE, MAX_SEC, SHIFT)) {
                state = "rec";
                recStart = now;
            }
        }
    }
    if (buttons.wasPressed(2)) {                 // C: play toggle
        if (state === "play") {
            audio.stop();
            state = "idle";
        } else if (fs.exists(REC_FILE)) {
            audio.stop();
            if (audio.playWav(REC_FILE)) state = "play";
        }
    }
    // Auto-stop at the max duration (the C side also enforces it).
    if (state === "rec" && now - recStart > MAX_SEC * 1000 + 500) {
        audio.recordStop();
        state = "idle";
    }

    // --- draw ---
    display.clear(0x0000);
    display.setText(10, 8, "WAV Recorder", 0x07FF);
    display.drawLine(8, 24, 312, 24, 0x07FF);

    if (state === "rec") {
        var info = audio.recordInfo();
        display.setText(10, 36, "REC  " + info.seconds.toFixed(1) + " s / " + MAX_SEC + " s", 0xF800);
        // level meter
        var lvl = audio.recordLevel();
        if (lvl >= 0) {
            display.fillRect(10, 64, 300, 22, 0x2104);
            var w = Math.round(300 * lvl / 100);
            display.fillRect(10, 64, w, 22, lvl > 85 ? 0xF800 : (lvl > 50 ? 0xFFE0 : 0x07E0));
        }
        display.setText(10, 96, "speak into the mic", 0xFFFF);
        display.setText(10, 112, RATE + " Hz 8-bit mono -> " + REC_FILE, 0x7BEF);
        display.setText(10, 210, "A: stop    hold B: menu", 0x7BEF);
    } else if (state === "play") {
        display.setTextSize(2);
        display.setText(60, 60, "PLAYING", 0x07E0);
        display.setTextSize(1);
        display.setText(60, 90, REC_FILE, 0xFFFF);
        display.setText(10, 210, "C: stop    hold B: menu", 0x7BEF);
    } else {
        var sz = fs.size(REC_FILE);
        display.setTextSize(2);
        display.setText(10, 40, sz > 0 ? (Math.round(sz / 1024) + " KB recorded") : "no recording yet", 0xFFFF);
        display.setTextSize(1);
        display.setText(10, 110, "A: record (max " + MAX_SEC + " s)", 0xFFE0);
        display.setText(10, 128, "C: play back", 0xFFE0);
        display.setText(10, 150, "files live on /storage — grab them", 0x7BEF);
        display.setText(10, 164, "from the web file manager", 0x7BEF);
        display.setText(10, 210, "hold B: menu", 0x7BEF);
    }
    display.flush();
}

m5stack.setLoop(loop);
console.log("wavrec started");
