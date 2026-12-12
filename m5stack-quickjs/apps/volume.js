// volume.js — speaker volume control
//
// Speaker: ESP32 internal DAC on GPIO25 (the Fire has no I2S codec).
// audio.volume takes 0..255; this app shows it as a 0..100% bar.
//
// Buttons:  C = volume up (+5)   B = volume down (-5)
//           A = test tone (300 ms beep at the current volume)
//           hold B = menu

var vol = 50;              // percent
audio.setup();
audio.volume(Math.round(vol * 255 / 100));

var lastChange = 0;

function loop() {
    var now = m5stack.millis();

    if (buttons.wasPressed(2)) {              // C = up
        vol += 5; if (vol > 100) vol = 100;
        audio.volume(Math.round(vol * 255 / 100));
        lastChange = now;
    }
    if (buttons.wasPressed(1)) {              // B = down
        vol -= 5; if (vol < 0) vol = 0;
        audio.volume(Math.round(vol * 255 / 100));
        lastChange = now;
    }
    if (buttons.wasPressed(0) && vol > 0) {   // A = test tone
        audio.tone(440, 300);
    }

    display.clear(0x0000);
    display.setText(10, 6, "Speaker volume (DAC G25)", 0x07FF);
    display.drawLine(8, 22, 312, 22, 0x07FF);

    // Big percent
    display.setTextSize(3);
    display.setText(110, 44, vol + "%", vol === 0 ? 0xF800 : 0x07E0);
    display.setTextSize(1);

    // Bar
    display.fillRect(15, 96, 290, 34, 0x2104);
    display.fillRect(15, 96, Math.round(290 * vol / 100), 34,
                    vol === 0 ? 0xF800 : (vol < 30 ? 0xFFE0 : 0x07E0));
    // Tick marks every 10%
    for (var i = 1; i < 10; i++) {
        display.drawLine(15 + i * 29, 130, 15 + i * 29, 136, 0x7BEF);
    }

    display.setText(15, 146, "raw: audio.volume(" + Math.round(vol * 255 / 100) + ")", 0x7BEF);
    if (vol === 0) display.setText(15, 164, "MUTED", 0xF800);

    display.setText(10, 196, "C: up   B: down   A: beep", 0xFFE0);
    display.setText(10, 216, "hold B: menu", 0x7BEF);
    display.flush();
}

m5stack.setLoop(loop);
console.log("volume demo started");