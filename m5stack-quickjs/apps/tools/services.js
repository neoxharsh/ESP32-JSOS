// Background Services Manager (/storage/apps/tools/services.js)
// A: Start/Stop selected   B: Next (hold 1s = menu)   C: Toggle Auto-Start

var sel = 0;
var dirty = true;
var lastPoll = 0;

function draw(list) {
    display.clear(0x0000);
    display.setTextSize(2);
    display.setText(10, 6, "SERVICES", 0x07FF);
    display.setText(180, 6, "(" + list.length + ")", 0xBDF7);
    display.drawLine(0, 28, 320, 28, 0x4208);

    if (!list.length) {
        display.setTextSize(1);
        display.setText(10, 50, "No services in /storage/services/", 0xBDF7);
    } else {
        if (sel >= list.length) sel = 0;
        var y = 38;
        for (var i = 0; i < list.length && i < 6; i++) {
            var s = list[i];
            if (i === sel) display.fillRect(6, y - 2, 308, 22, 0x18E3);
            display.setTextSize(1);
            var stCol = s.running ? 0x07E0 : (s.registered ? 0xFD20 : 0x7BEF);
            var stTxt = s.running ? "RUN " : (s.registered ? "STOP" : "IDLE");
            display.setText(10, y, s.name, i === sel ? 0xFFFF : 0xBDF7);
            display.setText(140, y, stTxt, stCol);
            display.setText(185, y, s.enabled ? "AUTO" : "OFF ", s.enabled ? 0x07FF : 0xF800);
            display.setText(225, y, "r:" + s.runs, 0x9CF3);
            if (s.lastErr) display.setText(14, y + 10, "err: " + s.lastErr, 0xF800);
            y += 25;
        }
    }

    display.drawLine(0, 200, 320, 200, 0x4208);
    display.setTextSize(2);
    display.setText(16, 210, "RUN/STP", 0x07E0);
    display.setText(134, 210, "NEXT", 0xFFE0);
    display.setText(238, 210, "AUTO", 0x07FF);
    display.flush();
}

m5stack.setLoop(function () {
    var now = m5stack.millis();
    var list = service.list();

    if (buttons.wasPressed(1) && list.length) {
        sel = (sel + 1) % list.length;
        dirty = true;
    }
    if (buttons.wasPressed(0) && list.length) {
        var s = list[sel];
        if (s.running) service.stop(s.name);
        else service.start(s.name);
        dirty = true;
    }
    if (buttons.wasPressed(2) && list.length) {
        var s2 = list[sel];
        service.enable(s2.name, !s2.enabled);
        dirty = true;
    }

    if (dirty || now - lastPoll >= 1000) {
        lastPoll = now;
        dirty = false;
        draw(service.list());
    }
});
