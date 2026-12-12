// audio.js — speaker scale loop + live microphone level
// Speaker: ESP32 DAC on GPIO25. Mic: analog ADC on GPIO34.

audio.setup();
audio.volume(150);

var melody = [262, 294, 330, 349, 392, 440, 494, 523];  // C major scale
var note = 0;
var noteStart = m5stack.millis();
var peak = 0;

function loop() {
    var now = m5stack.millis();

    // Next note every 260 ms (loops forever; hold B to leave)
    if (now - noteStart >= 260) {
        noteStart = now;
        note = (note + 1) % melody.length;
        audio.tone(melody[note], 250);
    }

    display.clear(0x0000);
    display.setText(10, 6, "Audio: scale + mic level", 0x07FF);
    display.drawLine(8, 22, 312, 22, 0x07FF);
    display.setText(10, 34, "note: " + melody[note] + " Hz", 0x07E0);

    // Mic level bar (0..4095) with slow peak decay
    var lvl = audio.micLevel();
    if (lvl > peak) peak = lvl; else peak = Math.round(peak * 0.97);
    var w = Math.round(lvl / 4095 * 288);
    var pw = Math.round(peak / 4095 * 288);
    display.fillRect(15, 66, 290, 26, 0x2104);
    if (pw > w) display.fillRect(15, 66, pw, 26, 0x39E7);   // peak marker
    display.fillRect(15, 66, w, 26, 0x07E0);
    display.setText(15, 98, "mic: " + lvl + " / 4095   (speak or blow)", 0xFFFF);

    display.setText(10, 214, "Hold B = menu", 0x7BEF);
    display.flush();
}

m5stack.setLoop(loop);
console.log("audio demo started");
