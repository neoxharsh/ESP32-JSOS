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

var apps = ["battery", "calendar", "volume", "gui", "netclock",
            "rgbtest", "progress", "weather", "webshow", "wavrec",
            "displaybench", "starfield", "plasma", "rain", "orbit",
            "pendulum", "life", "balls", "fire", "fractal",
            "neopixel", "imu", "mag", "audio", "wifiscan",
            "httpget", "wifi", "ble", "sd", "i2c", "spi",
            "ball", "wave", "triangle"];
var PAGE_SIZE = 5;   // menu rows per page (screen fits 5)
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
    display.setTextSize(1);
    drawBorder();

    var pages = Math.ceil(apps.length / PAGE_SIZE);
    var page = Math.floor(selected / PAGE_SIZE);

    var clockStr = menuClock();
    display.setText(10, 10, "M5OS - App Launcher [" + (page + 1) + "/" + pages + "]", 0x07FF);
    display.setText(display.width - 10 - clockStr.length * 5, 10, clockStr, 0xFFE0);
    display.drawLine(6, 28, display.width - 7, 28, 0x07FF);

    var first = page * PAGE_SIZE;
    var last = Math.min(first + PAGE_SIZE, apps.length);
    for (var i = first; i < last; i++) {
        var yy = 40 + (i - first) * 28;
        if (i === selected) {
            display.fillRect(16, yy - 4, 230, 22, 0x07E0);
            display.setText(26, yy, (i + 1) + ". " + apps[i] + ".js", 0x0000);
        } else {
            display.setText(26, yy, (i + 1) + ". " + apps[i] + ".js", 0x07FF);
        }
    }

    if (lastError) display.setText(12, 180, lastError, 0xF800);

    display.setText(12, 198, "A:Run  B:Up  C:Down", 0xFFE0);
    var ip = wifi.ip();
    var ipText = ip
        ? ("IP: " + ip + " | m5fire.local | AP: 192.168.4.1")
        : "WiFi: offline | AP: 192.168.4.1";
    display.setText(12, 220, ipText, ip ? 0x07E0 : 0xFD20);
    display.flush();
}

function p2(v) { return v < 10 ? "0" + v : "" + v; }

// Live date + clock for the menu header. The Fire has no RTC battery, so an
// unsynced clock reads 1970 — show dashes until time is sane (> 2020).
function menuClock() {
    var n = time.now();
    if (n.y < 2020) return "----/--/-- --:--:--";
    return n.y + "-" + p2(n.mo) + "-" + p2(n.d) + " " +
           p2(n.h) + ":" + p2(n.mi) + ":" + p2(n.s);
}

console.log("M5OS menu booting...");
console.log("Display:", display.width, "x", display.height);

// Kiosk mode: settings.bootApp auto-launches an app at boot ("" = menu).
// If the app fails to start, runApp leaves us in the menu — safe.
var _bootApp = settings.get("bootApp");
if (typeof _bootApp === "string" && _bootApp.length) {
    console.log("bootApp:", _bootApp);
    runApp(_bootApp);
}