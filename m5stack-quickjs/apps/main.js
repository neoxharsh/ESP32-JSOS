// main.js - M5OS launcher / menu (the boot app)
//
// How it works:
//  - The shell registers itself with the real C setLoop(), then overrides
//    the m5stack.setLoop property. Apps launched below register their loop
//    with the override, so the shell keeps control of the C loop and
//    delegates to the running app.
//  - m5stack.runApp("name.js") evaluates /storage/apps/<name>.js.
//  - Inside an app: hold B for 1 second to return to this menu.
//  - If an app throws, we log it and return to the menu.

var apps = ["ball", "wave", "triangle"];
var selected = 0;
var runningApp = null;   // name of the app being run (null = menu mode)
var appLoop = null;      // loop function registered by the running app
var holdStart = -1;      // millis() when B was first pressed inside an app
var lastError = "";
var suppressB = false;   // after exiting an app via B-hold, ignore B until released

function backToMenu() {
    runningApp = null;
    appLoop = null;
    holdStart = -1;
    suppressB = true;    // B is still held from the exit; don't let it act as a menu press
}

function shellLoop() {
    if (runningApp && appLoop) {
        // App mode: hold B for 1 second -> back to menu
        if (buttons.isPressed(1)) {
            if (holdStart < 0) holdStart = m5stack.millis();
            else if (m5stack.millis() - holdStart >= 1000) {
                backToMenu();
                return;
            }
        } else {
            holdStart = -1;
        }
        try {
            appLoop();
        } catch (e) {
            console.log("App error:", e);
            lastError = "ERR in " + runningApp;
            backToMenu();
        }
    } else {
        // Menu mode
        drawMenu();
        handleMenuButtons();
    }
}

// 1) Register the shell with the real C binding...
m5stack.setLoop(shellLoop);
// 2) ...then override the property so apps register with the shell instead.
m5stack.setLoop = function (fn) {
    appLoop = fn;
};

function runApp(name) {
    lastError = "";
    runningApp = name;
    appLoop = null;
    var ok = m5stack.runApp(name + ".js");
    if (!ok || !appLoop) {
        console.log("App failed to start:", name);
        lastError = "Cannot run " + name;
        runningApp = null;
    }
}

function handleMenuButtons() {
    if (buttons.wasPressed(0)) {              // A - run selected app
        console.log("Launching", apps[selected] + ".js");
        runApp(apps[selected]);
    }
    if (suppressB) {
        // Just returned from an app by holding B: wait for B to be released
        // before accepting it as a menu "up" press (otherwise the still-held
        // B registers as a phantom press and jumps the selection).
        if (!buttons.isPressed(1)) suppressB = false;
    } else if (buttons.wasPressed(1)) {       // B - up
        selected--;
        if (selected < 0) selected = apps.length - 1;
    }
    if (buttons.wasPressed(2)) {              // C - down
        selected++;
        if (selected >= apps.length) selected = 0;
    }
}

function drawBorder() {
    var c = 0x07FF; // cyan
    display.fillRect(0, 0, display.width, 2, c);
    display.fillRect(0, display.height - 2, display.width, 2, c);
    display.fillRect(0, 0, 2, display.height, c);
    display.fillRect(display.width - 2, 0, 2, display.height, c);
}

function drawMenu() {
    display.clear(0x0000);
    drawBorder();

    display.setText(12, 10, "M5OS - App Launcher", 0x07FF);  // (x, y, text, color)
    display.drawLine(6, 28, display.width - 7, 28, 0x07FF);

    for (var i = 0; i < apps.length; i++) {
        var yy = 40 + i * 28;
        if (i === selected) {
            display.fillRect(16, yy - 4, 230, 22, 0x07E0);
            display.setText(26, yy, (i + 1) + ". " + apps[i] + ".js", 0x0000);
        } else {
            display.setText(26, yy, (i + 1) + ". " + apps[i] + ".js", 0x07FF);
        }
    }

    if (lastError) display.setText(12, 140, lastError, 0xF800);

    display.setText(12, 192, "A:Run  B:Up  C:Down", 0xFFE0);
    display.setText(12, 210, "Hold B in app = menu", 0x7BEF);
    display.flush();
}

console.log("M5OS menu booting...");
console.log("Display:", display.width, "x", display.height);