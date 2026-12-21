// human.js — Wi-Fi CSI Human / Motion Presence Detector
// Firmware: js_csi (52-subcarrier LLTF + gateway ICMP probe @ 25 Hz)
// Native DSP: lib/wifi_human.elf (AGC-normalized subcarrier MAD + heatmap)
//
// Buttons:
//   A       = Calibrate empty-room quiet baseline (~1.5 s)
//   tap B   = Toggle audible motion alert chime (SFX ON/OFF)
//   C       = Toggle view (Subcarriers+Motion Graph / CSI Waterfall) or hold?
//             tap C = Cycle sensitivity (Low -> Med -> High) | wait: hold A = view?
//   Let's keep all 3 buttons dead simple:
//     A       = Calibrate baseline
//     tap B   = Toggle view (Radar Graph / Waterfall)
//     C       = Cycle sensitivity (LOW -> MED -> HIGH) + hold C (0.7s) toggles Alert Sound!
//     hold B  = Stop CSI & return to menu

try { audio.stop(); } catch (e) {}
try { neopixel.setup(15, 10, 120); } catch (e) {}

var wh = loadNative("lib/wifi_human.elf");
wh.start(25);

var SENS = ["LOW", "MED", "HIGH"];
var sensIdx = 1;
var viewMode = 0; // 0 = Subcarrier + Motion curve, 1 = 52-subcarrier Waterfall
var sfxOn = false;
var wasDetected = false;
var lastChimeAt = 0;

var bDownAt = -1;
var cDownAt = -1;
var cHandledHold = false;

display.clear(0x0000);

function cleanup() {
    try { wh.stop(); } catch (e) {}
    try { audio.stop(); } catch (e) {}
    try { neopixel.off(); } catch (e) {}
}

function loop() {
    var now = m5stack.millis();

    if (buttons.wasPressed(0)) {
        wh.calibrate();
    }

    if (buttons.isPressed(2)) {
        if (cDownAt < 0) {
            cDownAt = now;
            cHandledHold = false;
        } else if (!cHandledHold && now - cDownAt >= 650) {
            cHandledHold = true;
            sfxOn = !sfxOn;
            if (!sfxOn) try { audio.stop(); } catch (e) {}
        }
    } else if (cDownAt >= 0) {
        if (!cHandledHold) sensIdx = (sensIdx + 1) % SENS.length;
        cDownAt = -1;
    }

    if (buttons.isPressed(1)) {
        if (bDownAt < 0) bDownAt = now;
        else if (now - bDownAt >= 850) cleanup();
    } else if (bDownAt >= 0) {
        if (now - bDownAt < 600) viewMode = viewMode === 0 ? 1 : 0;
        bDownAt = -1;
    }

    var st = wh.step(sensIdx, viewMode) || {
        frames: 0, pps: 0, rssi: -100, pct: 0, detected: false, calLeft: 0
    };

    if (sfxOn && st.calLeft === 0 && st.detected) {
        if (!wasDetected || (now - lastChimeAt >= 1200)) {
            lastChimeAt = now;
            try { audio.tone(1046, 70); } catch (e) {}
        }
    }
    wasDetected = st.detected;

    // Header (y=0..24)
    var hdrBg = st.detected ? 0x6000 : 0x0841;
    display.fillRect(0, 0, 320, 25, hdrBg);
    display.setTextSize(1);
    display.setText(8, 7, "WIFI CSI RADAR", 0x07FF);

    if (st.calLeft > 0) {
        display.fillRect(116, 4, 96, 16, 0x8200);
        display.setText(122, 7, "CAL (" + st.calLeft + ")", 0xFFE0);
    } else if (st.detected) {
        display.fillRect(116, 4, 108, 16, 0xF800);
        display.setText(124, 7, "HUMAN MOTION!", 0xFFFF);
    } else {
        display.fillRect(116, 4, 72, 16, 0x03E0);
        display.setText(128, 7, "CLEAR", 0xFFFF);
    }

    display.setText(232, 7, st.pps + "Hz " + st.rssi + "dB", 0xFFFF);
    display.drawLine(0, 25, 319, 25, 0x2945);

    // Subtle labels on top of plot
    if (viewMode === 0) {
        display.setText(12, 30, "52 OFDM Subcarriers (cyan=live green=base)", 0x7BEF);
        display.setText(12, 122, "Motion: " + st.pct + "%", st.detected ? 0xF800 : 0x07E0);
        display.setText(254, 122, "Trig:36%", 0xFFE0);
    } else {
        display.setText(12, 28, "CSI Subcarrier Heatmap (52 ch x time)", 0x7BEF);
        display.setText(252, 28, st.pct + "%", st.detected ? 0xF800 : 0x07E0);
    }

    // Footer (y=206..239)
    display.fillRect(0, 206, 320, 34, 0x0000);
    display.drawLine(0, 206, 319, 206, 0x2945);
    display.setText(8, 210, "Sens:" + SENS[sensIdx] + "  View:" + (viewMode === 0 ? "Graph" : "Map") +
                    "  Alert:" + (sfxOn ? "ON" : "OFF") + "  Pkts:" + st.frames, 0x7BEF);
    display.setText(8, 224, "A:Calibrate  B:View  C:Sens(hold=Sfx)  holdB:Menu", 0x39E7);

    display.flush();
}

m5stack.setLoop(loop);
console.log("wifi csi human detector started");
