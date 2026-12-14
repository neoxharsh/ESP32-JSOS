// life.js — native 80x60 Conway's Game of Life via /storage/life.elf
//
// Buttons: A = reseed   hold B 1s = return to menu

var life = loadNative("lib/life.elf");
life.seed();

var fpsFrames = 0, lastFpsMs = m5stack.millis(), fps = 0;
display.clear(0x0000);

function loop() {
    if (buttons.wasPressed(0)) life.seed();
    life.step();

    fpsFrames++;
    var now = m5stack.millis();
    if (now - lastFpsMs >= 500) {
        fps = Math.round(fpsFrames * 1000 / (now - lastFpsMs));
        fpsFrames = 0;
        lastFpsMs = now;
    }
    display.setText(4, 2, "native life " + fps + "fps  A:seed", 0x5AEB);
    display.flush();
}

m5stack.setLoop(loop);
console.log("life (native) started");
