// spectrum.js — Real-Time 128-pt Audio FFT Spectrum Analyzer & Sound Meter
// Native module: lib/spectrum.elf (ADC1 mic capture + Radix-2 FFT + NeoPixel VU)
//
// Buttons:
//   A       = cycle gain (x1 / x2 / x4 / Auto AGC)
//   tap B   = freeze / resume + reset peak hold
//   C       = switch mode (24-Band Bars / Scope+FFT / Waterfall)
//   hold B  = return to menu

try { audio.stop(); } catch (e) {}
try { neopixel.setup(15, 10, 120); } catch (e) {}

var spec = loadNative("lib/spectrum.elf");
spec.init(8000);

var MODES = ["BARS", "SCOPE", "WFALL"];
var GAINS = ["x1", "x2", "x4", "AGC"];

var mode = 0;
var gainIdx = 3;
var frozen = 0;
var maxDb = 30;
var bDownAt = -1;
var lastMs = m5stack.millis();
var fpsAvg = 0;

display.clear(0x0000);

function cleanup() {
    try { neopixel.off(); } catch (e) {}
}

function loop() {
    var now = m5stack.millis();
    var dt = now - lastMs;
    lastMs = now;
    if (dt > 0) {
        var inst = 1000 / dt;
        fpsAvg = fpsAvg ? (fpsAvg * 0.85 + inst * 0.15) : inst;
    }

    if (buttons.wasPressed(0)) {
        gainIdx = (gainIdx + 1) % GAINS.length;
        spec.resetPeaks();
    }
    if (buttons.wasPressed(2)) {
        mode = (mode + 1) % MODES.length;
        if (mode !== 2) spec.resetPeaks();
    }

    if (buttons.isPressed(1)) {
        if (bDownAt < 0) bDownAt = now;
        else if (now - bDownAt >= 850) cleanup();
    } else if (bDownAt >= 0) {
        if (now - bDownAt < 600) {
            frozen = frozen ? 0 : 1;
            if (!frozen) {
                spec.resetPeaks();
                maxDb = 30;
            }
        }
        bDownAt = -1;
    }

    var st = spec.step(mode, gainIdx, frozen) || { db: 35, peakHz: 0, rmsMilli: 0 };
    if (!frozen && st.db > maxDb) maxDb = st.db;

    // Header bar (y: 0..24)
    display.fillRect(0, 0, 320, 25, 0x0841);
    display.setTextSize(1);
    display.setText(8, 7, "SPECTRUM", 0x07FF);
    display.setText(70, 7, MODES[mode], 0xFFE0);
    display.setText(114, 7, GAINS[gainIdx], 0xFD20);

    var dbCol = st.db > 82 ? 0xF800 : (st.db > 65 ? 0xFFE0 : 0x07E0);
    display.setText(152, 7, st.db + "dB", dbCol);
    display.setText(198, 7, "Pk:" + st.peakHz + "Hz", 0xFFFF);
    if (frozen) {
        display.fillRect(272, 4, 42, 16, 0xF800);
        display.setText(278, 7, "HOLD", 0xFFFF);
    } else {
        display.setText(276, 7, Math.round(fpsAvg) + "f", 0x7BEF);
    }
    display.drawLine(0, 25, 319, 25, 0x2945);

    // Plot frame border
    display.drawLine(7, 25, 7, 206, 0x2104);
    display.drawLine(312, 25, 312, 206, 0x2104);
    display.drawLine(7, 206, 312, 206, 0x2104);

    // Footer + frequency axis
    display.fillRect(0, 207, 320, 33, 0x0000);
    if (mode === 2) {
        display.setText(8, 210, "Time -> (62Hz..4kHz)", 0x7BEF);
    } else {
        display.setText(8, 210, "62Hz    400     1k     2k     4kHz", 0x7BEF);
    }
    display.setText(250, 210, "Max:" + maxDb + "dB", 0xFD20);
    display.setText(8, 224, "A:Gain(" + GAINS[gainIdx] + ") B:Hold C:Mode holdB:Menu", 0x39E7);

    display.flush();
}

m5stack.setLoop(loop);
console.log("spectrum analyzer started (Fs=8000 Hz, 128-pt FFT)");
