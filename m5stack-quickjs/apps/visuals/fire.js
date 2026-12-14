// fire.js — native 320x240 fire effect via /storage/fire.elf
//
// Buttons: hold B 1s = return to menu

var fire = loadNative("lib/fire.elf");
var fpsFrames = 0, lastFpsMs = m5stack.millis(), fps = 0;

display.clear(0x0000);

function loop() {
    fire.step();

    fpsFrames++;
    var now = m5stack.millis();
    if (now - lastFpsMs >= 500) {
        fps = Math.round(fpsFrames * 1000 / (now - lastFpsMs));
        fpsFrames = 0;
        lastFpsMs = now;
    }
    display.setText(4, 2, "native fire " + fps + "fps", 0x5AEB);
    display.flush();
}

m5stack.setLoop(loop);
console.log("fire (native) started");
