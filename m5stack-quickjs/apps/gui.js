// gui.js — reusable 3-button UI widgets + a live "Control Panel" demo
//
// This file is a TEMPLATE: the widget framework at the bottom is generic —
// copy it into your own apps and add widgets that do what you want.
// Everything on screen here controls real hardware (speaker, LED bar).
//
// ── Interaction model (3 buttons: A / B / C) ─────────────────────────────
//   VIEW mode (default):
//     B = previous widget      C = next widget
//     A = activate focused widget:
//         toggle   -> flips
//         button   -> fires its action
//         selector -> next option
//         slider   -> enters ADJUST mode
//   ADJUST mode (sliders):
//     B = decrease   C = increase   A = leave adjust mode
//   Hold B for 1 s anywhere = back to menu (handled by the shell).
//
// ── Widget anatomy ────────────────────────────────────────────────────────
//   { name, type, ...state,
//     onActivate(),      // called when A hits it
//     onAdjust(dir),     // called for B(-1)/C(+1) in adjust mode
//     draw(y, focused)   // paints its row; must not change text size
//   }

var widgets = [];
var focus = 0;

function addWidget(w) { widgets.push(w); }

// ─────────────────────────────────────────────────────────────────────────
// Factory helpers for the four widget types
// ─────────────────────────────────────────────────────────────────────────

function makeToggle(name, initial, onChange) {
    return {
        name: name, type: "toggle", value: !!initial,
        onActivate: function () { this.value = !this.value; if (onChange) onChange(this); },
        draw: function (y, focused) {
            display.setText(16, y + 4, this.name, focused ? 0x07E0 : 0xFFFF);
            var box = focused ? 0x07E0 : 0x7BEF;
            display.drawLine(230, y + 2, 290, y + 2, box);
            display.drawLine(230, y + 20, 290, y + 20, box);
            display.drawLine(230, y + 2, 230, y + 20, box);
            display.drawLine(290, y + 2, 290, y + 20, box);
            if (this.value) display.fillRect(234, y + 6, 52, 10, 0x07E0);
            display.setText(296, y + 4, this.value ? "ON" : "OFF",
                            this.value ? 0x07E0 : 0x7BEF);
        }
    };
}

function makeButton(name, onFire) {
    return {
        name: name, type: "button",
        onActivate: function () { if (onFire) onFire(this); },
        draw: function (y, focused) {
            display.setText(16, y + 4, this.name, focused ? 0x07E0 : 0xFFFF);
            display.fillRect(230, y + 2, 60, 18, focused ? 0x07E0 : 0x2104);
            display.setText(238, y + 4, "FIRE", focused ? 0x0000 : 0x7BEF);
        }
    };
}

function makeSlider(name, min, max, initial, onChange) {
    return {
        name: name, type: "slider",
        min: min, max: max, value: initial,
        onActivate: function () { /* enters adjust mode (handled in loop) */ },
        onAdjust: function (dir) {
            this.value += dir * Math.max(1, Math.round((this.max - this.min) / 20));
            if (this.value < this.min) this.value = this.min;
            if (this.value > this.max) this.value = this.max;
            if (onChange) onChange(this);
        },
        draw: function (y, focused) {
            display.setText(16, y + 4, this.name, focused ? 0x07E0 : 0xFFFF);
            display.fillRect(120, y + 6, 130, 10, 0x2104);
            var w = Math.round(130 * (this.value - this.min) / (this.max - this.min));
            display.fillRect(120, y + 6, w, 10, focused ? 0x07E0 : 0x07FF);
            display.setText(258, y + 4, this.value + "", focused ? 0x07E0 : 0xFFFF);
        }
    };
}

function makeSelector(name, options, initial, onChange) {
    return {
        name: name, type: "selector",
        options: options, value: initial || 0,
        onActivate: function () {
            this.value = (this.value + 1) % this.options.length;
            if (onChange) onChange(this);
        },
        draw: function (y, focused) {
            display.setText(16, y + 4, this.name, focused ? 0x07E0 : 0xFFFF);
            var opt = this.options[this.value];
            display.setText(150, y + 4, "< " + opt + " >", focused ? 0x07E0 : 0x07FF);
        }
    };
}

// ─────────────────────────────────────────────────────────────────────────
// The demo panel: every widget drives real hardware
// ─────────────────────────────────────────────────────────────────────────

var ledOn = true;
var ledColors = [
    [255, 0, 0], [0, 255, 0], [0, 90, 255], [255, 255, 255], [0, 0, 0]  // last = rainbow
];
var ledColorNames = ["Red", "Green", "Blue", "White", "Rainbow"];
var sampleTextSize = 2;
var flashUntil = 0;

neopixel.setup(15, 10, 140);

function applyLeds() {
    if (!ledOn) { neopixel.fill(0, 0, 0); neopixel.show(); return; }
    var sel = widgets[2].value;
    if (sel === 4) return;                    // rainbow handled in loop()
    var c = ledColors[sel];
    neopixel.fill(c[0], c[1], c[2]);
    neopixel.show();
}

addWidget(makeSlider("Speaker vol", 0, 100, 60, function (s) {
    audio.volume(Math.round(s.value * 255 / 100));
}));
addWidget(makeToggle("LED bar", true, function () { applyLeds(); }));
addWidget(makeSelector("LED color", ledColorNames, 1, function () { applyLeds(); }));
addWidget(makeButton("Beep 880 Hz", function () { audio.tone(880, 200); }));
addWidget(makeSelector("Text size", ["1","2","3","4","5","6","7","8"], 0, function (s) {
    sampleTextSize = s.value + 1;
}));
addWidget(makeButton("Flash screen", function () { flashUntil = m5stack.millis() + 150; }));

audio.volume(Math.round(widgets[0].value * 255 / 100));

// ─────────────────────────────────────────────────────────────────────────
// Main loop: navigation + drawing
// ─────────────────────────────────────────────────────────────────────────

var adjusting = false;       // true while a slider is being adjusted
var t = 0;

function loop() {
    var now = m5stack.millis();
    t = (t + 2) % 360;

    // --- navigation ---
    if (!adjusting) {
        if (buttons.wasPressed(1)) focus = (focus + widgets.length - 1) % widgets.length;
        if (buttons.wasPressed(2)) focus = (focus + 1) % widgets.length;
        if (buttons.wasPressed(0)) {
            var w = widgets[focus];
            if (w.type === "slider") {
                adjusting = true;             // enter adjust mode
            } else {
                w.onActivate();
            }
        }
    } else {
        if (buttons.wasPressed(1)) widgets[focus].onAdjust(-1);
        if (buttons.wasPressed(2)) widgets[focus].onAdjust(+1);
        if (buttons.wasPressed(0)) adjusting = false;
    }

    // --- rainbow LED animation ---
    if (ledOn && widgets[2].value === 4) {
        for (var i = 0; i < 10; i++) {
            var h = (t * 3 + i * 36) % 360;
            var c = hsvToRgb(h, 1.0, 0.7);
            neopixel.setPixel(i, c[0], c[1], c[2]);
        }
        neopixel.show();
    }

    // --- drawing ---
    display.clear(0x0000);
    display.setTextSize(1);
    display.setText(10, 4, "GUI widgets — 3-button control", 0x07FF);
    display.drawLine(8, 20, 312, 20, 0x07FF);

    for (var i = 0; i < widgets.length; i++) {
        var y = 24 + i * 30;
        var focused = (i === focus);
        if (focused) {
            display.fillRect(8, y, 304, 26, 0x1082);
            display.setText(2, y + 4, ">", 0x07E0);
        }
        widgets[i].draw(y, focused);
    }

    // live text-size sample (uses the selected size, then restores 1)
    display.setTextSize(sampleTextSize);
    display.setText(16, 24 + widgets.length * 30 + 2,
                    "sample text", sampleTextSize >= 5 ? 0xFFE0 : 0x7BEF);
    display.setTextSize(1);

    var mode = adjusting ? ("ADJUST: B/C change, A ok") : "B/C: move   A: activate";
    if (now < flashUntil) {
        display.fillRect(0, 0, display.width, display.height, 0xFFFF);
    }
    display.setText(10, 226, mode, adjusting ? 0xFFE0 : 0x39E7);
    display.flush();
}

function hsvToRgb(h, s, v) {
    var c = v * s;
    var x = c * (1 - Math.abs((h / 60) % 2 - 1));
    var m = v - c;
    var r = 0, g = 0, b = 0;
    if (h < 60)       { r = c; g = x; }
    else if (h < 120) { r = x; g = c; }
    else if (h < 180) { g = c; b = x; }
    else if (h < 240) { g = x; b = c; }
    else if (h < 300) { r = x; b = c; }
    else              { r = c; b = x; }
    return [Math.round((r + m) * 255), Math.round((g + m) * 255), Math.round((b + m) * 255)];
}

m5stack.setLoop(loop);
console.log("gui demo started:", widgets.length, "widgets");