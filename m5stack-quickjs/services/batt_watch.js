// Sample Background Service (/storage/services/batt_watch.js)
// Persists across foreground app switches and menu navigation.

var lastLowWarn = 0;

service.register("batt_watch", function () {
    var st = power.status();
    globalThis.m5osBatt = st;
    if (st && st.ok && st.level >= 0 && st.level <= 25 && !st.charging) {
        var now = m5stack.millis();
        if (now - lastLowWarn >= 60000) {
            lastLowWarn = now;
            console.log("[batt_watch] Low battery:", st.level + "%");
        }
    }
}, 15000);
