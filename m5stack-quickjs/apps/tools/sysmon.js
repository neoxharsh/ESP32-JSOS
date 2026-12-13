// sysmon.js — System memory & battery sparkline using ES module imports ("math", "ui")
import { stats } from "math";
import { drawHeader, drawFooter, drawBar, drawSparkline, rgb565 } from "ui";

var psramHist = [];
var iramHist = [];
var lastSample = -1000;
var mode = 0;

function kb(n) { return Math.round(n / 1024); }

m5stack.setLoop(function () {
    if (buttons.wasPressed(buttons.keys.KEY_A)) mode = (mode + 1) % 2;
    if (buttons.wasPressed(buttons.keys.KEY_C)) {
        m5stack.gc();
        lastSample = -1000;
    }

    var now = m5stack.millis();
    if (now - lastSample >= 500) {
        lastSample = now;
        var m = m5stack.memInfo();
        psramHist.push(kb(m.psramHeapFree));
        iramHist.push(kb(m.internalFree));
        if (psramHist.length > 48) psramHist.shift();
        if (iramHist.length > 48) iramHist.shift();

        var bat = power.level();
        var chg = power.isCharging();
        var wf = wifi.status();
        var pUsed = 100 - Math.round((m.psramHeapFree * 100) / (m.psramHeapTotal || 1));
        var iUsed = 100 - Math.round((m.internalFree * 100) / (m.internalTotal || 1));
        var st = stats(mode === 0 ? psramHist : iramHist);

        display.clear(display.BLACK);
        drawHeader("SYSTEM MONITOR", Math.floor(now / 1000) + "s");

        display.setTextSize(1);
        display.setText(10, 32, "PSRAM Free: " + kb(m.psramHeapFree) + " / " + kb(m.psramHeapTotal) + " KB (" + pUsed + "% used)", display.WHITE);
        drawBar(10, 44, 300, 12, pUsed, rgb565(40, 200, 120));

        display.setText(10, 64, "IRAM Free:  " + kb(m.internalFree) + " / " + kb(m.internalTotal) + " KB (" + iUsed + "% used)", display.WHITE);
        drawBar(10, 76, 300, 12, iUsed, rgb565(60, 170, 255));

        display.setText(10, 96, "Battery: " + bat + "%" + (chg ? " (CHG)" : "") + "   WiFi: " + (wf.ip || "offline"), display.YELLOW);
        drawBar(10, 108, 300, 10, bat, bat > 25 ? display.YELLOW : display.RED);

        var title = (mode === 0 ? "PSRAM" : "IRAM") + " Free (KB)  min:" + Math.round(st.min) + " max:" + Math.round(st.max) + " avg:" + Math.round(st.mean);
        display.setText(10, 128, title, display.CYAN);
        drawSparkline(10, 140, 300, 72, mode === 0 ? psramHist : iramHist, mode === 0 ? display.GREEN : display.CYAN);

        drawFooter("A:Switch Graph  C:Run GC  B(hold):Exit");
        display.flush();
    }
});

console.log("sysmon started (imported math + ui)");
