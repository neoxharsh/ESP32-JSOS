// httpget.js — HTTP client demo (net.get)
//
// Buttons:  B/C = pick URL   A = fetch   hold B = menu
//
// Requires Wi-Fi STA connected (set wifi.json via the web file manager so
// it auto-connects at boot). First preset is the Fire's OWN web server —
// the device fetching its own file manager over the network.

var URLS = [
    "http://192.168.4.1/",
    "http://192.168.4.1/api/status",
    "http://example.com/",
    "http://connectivitycheck.gstatic.com/generate_204",
];
var sel = 0;
var fetching = false;
var result = null;       // {ok, status, body, bytes, ms, error}
var resultUrl = "";

function loop() {
    var now = m5stack.millis();

    if (!fetching) {
        if (buttons.wasPressed(1)) { sel = (sel + URLS.length - 1) % URLS.length; result = null; }
        if (buttons.wasPressed(2)) { sel = (sel + 1) % URLS.length; result = null; }
        if (buttons.wasPressed(0)) {
            fetching = true;
            result = null;
            resultUrl = URLS[sel];
            console.log("fetching", URLS[sel]);
            result = net.get(URLS[sel], 6000);   // blocking (<= 6 s)
            console.log("fetch done:", result.ok, result.status || result.error,
                        result.bytes || 0, "bytes in", result.ms, "ms");
            fetching = false;
        }
    }

    display.clear(0x0000);
    display.setTextSize(1);
    display.setText(10, 6, "HTTP GET (net.get)", 0x07FF);
    display.drawLine(8, 22, 312, 22, 0x07FF);

    // URL picker
    var u = URLS[sel];
    if (u.length > 34) u = u.substring(0, 33) + ".";
    display.setText(16, 30, (sel + 1) + "/" + URLS.length + ": " + u, 0xFFFF);

    var w = { state: "?" };
    try { w = wifi.status(); } catch (e) {}
    display.setText(16, 48, "wifi: " + w.state + (w.ip ? " " + w.ip : ""),
                    w.state === "connected" ? 0x07E0 : 0xFFE0);

    if (fetching) {
        display.setText(16, 90, "fetching... (UI blocks)", 0xFFE0);
    } else if (!result) {
        display.setText(16, 90, "A: fetch this URL", 0x7BEF);
    } else if (!result.ok) {
        display.setText(16, 90, "FAILED: " + (result.error || "?"), 0xF800);
        display.setText(16, 110, "(" + result.ms + " ms)", 0x7BEF);
    } else {
        display.setText(16, 90, "HTTP " + result.status + "  " + result.bytes + " B  " +
                         result.ms + " ms", result.status === 200 ? 0x07E0 : 0xFFE0);
        // Body preview (strip CRs, first ~450 chars)
        var body = (result.body || "").replace(/\r/g, "");
        if (body.length > 450) body = body.substring(0, 450) + "...";
        var lines = body.split("\n");
        var y = 110;
        for (var i = 0; i < lines.length && y < 214; i++) {
            var ln = lines[i];
            if (ln.length > 40) ln = ln.substring(0, 39) + ".";
            display.setText(16, y, ln, 0x7BEF);
            y += 13;
        }
    }

    display.setText(10, 226, "B/C: URL   A: fetch   hold B: menu", 0x39E7);
    display.flush();
}

m5stack.setLoop(loop);
console.log("httpget started");