// webimg.js — Random Web Pictures Viewer
//
// Fetches random JPEG/PNG photos over HTTPS and decodes them directly into
// the display framebuffer via net.getBytes() + display.drawImage().
//
// Controls:
//   A = Next random picture   C = Switch source & fetch
//   B tap = Toggle HUD overlay   Hold B = Menu

var SOURCES = [
    { name: "Picsum Photo", type: "direct", url: "https://picsum.photos/320/240" },
    { name: "Picsum B&W",   type: "direct", url: "https://picsum.photos/320/240?grayscale" },
    { name: "Random Cat",   type: "direct", url: "https://cataas.com/cat?width=320&height=240" },
    { name: "Random Dog",   type: "json",   url: "https://dog.ceo/api/breeds/image/random", field: "message" }
];

var srcIdx = 0;
var showHud = true;
var hasImage = false;
var lastBytes = null;
var infoText = "";
var errText = "";
var dirty = true;
var pendingFetch = false;
var bDownAt = -1;
var prevB = false;

function drawStatus(msg, color) {
    display.clear(0x0000);
    display.setTextSize(1);
    display.setText(10, 8, "Web Pictures — " + SOURCES[srcIdx].name, 0x07FF);
    display.drawLine(6, 22, 313, 22, 0x07FF);
    display.setText(14, 108, msg, color || 0xFFE0);
    display.setText(10, 222, "A:Next  B:HUD  C:Source  HoldB:Menu", 0xFFE0);
    display.flush();
}

function renderPicture() {
    display.clear(0x0000);
    var dr = display.drawImage(lastBytes, 0, 0, 320, 240);
    if (!dr || !dr.ok) {
        errText = "Decode error: " + (dr && dr.error ? dr.error : "unknown");
        hasImage = false;
        lastBytes = null;
        dirty = true;
        return null;
    }
    if (showHud) {
        display.fillRect(0, 0, 320, 18, 0x0000);
        display.setText(6, 5, infoText, 0x07E0);
        display.fillRect(0, 220, 320, 20, 0x0000);
        display.setText(6, 225, "A:Next  B:HUD  C:Source  HoldB:Menu", 0xFFE0);
    }
    display.flush();
    return dr;
}

function fetchPicture() {
    var src = SOURCES[srcIdx];
    errText = "";
    if (!wifi.ip()) {
        errText = "Wi-Fi not connected";
        hasImage = false;
        lastBytes = null;
        dirty = true;
        return;
    }

    drawStatus("Fetching " + src.name + "...", 0xFFE0);

    var imgUrl = src.url;
    if (src.type === "json") {
        var jr = net.getJSON(src.url, 10000);
        if (!jr.ok || !jr.data || !jr.data[src.field]) {
            errText = "API error: " + (jr.error || ("HTTP " + jr.status));
            hasImage = false;
            lastBytes = null;
            dirty = true;
            return;
        }
        imgUrl = jr.data[src.field];
    }

    var res = net.getBytes(imgUrl, 15000, 524288);
    if (!res.ok || res.status < 200 || res.status >= 300 || !res.data) {
        errText = "Fetch failed: " + (res.error || ("HTTP " + res.status));
        hasImage = false;
        lastBytes = null;
        dirty = true;
        return;
    }

    lastBytes = res.data;
    infoText = src.name + "  " + Math.round(res.bytes / 1024) + "KB  " + res.ms + "ms";
    var dr = renderPicture();
    if (!dr) return;

    hasImage = true;
    infoText = src.name + "  " + dr.w + "x" + dr.h + "  " +
               Math.round(res.bytes / 1024) + "KB  " + res.ms + "ms";
    if (showHud) {
        display.fillRect(0, 0, 320, 18, 0x0000);
        display.setText(6, 5, infoText, 0x07E0);
        display.flush();
    }
    dirty = false;
}

function handleInput() {
    if (buttons.wasPressed(0)) {
        pendingFetch = true;
    }
    if (buttons.wasPressed(2)) {
        srcIdx = (srcIdx + 1) % SOURCES.length;
        pendingFetch = true;
    }
    var bDown = buttons.isPressed(1);
    if (bDown && !prevB) {
        bDownAt = m5stack.millis();
    } else if (!bDown && prevB) {
        if (bDownAt >= 0 && m5stack.millis() - bDownAt < 650) {
            showHud = !showHud;
            if (hasImage && lastBytes) {
                renderPicture();
            }
        }
        bDownAt = -1;
    }
    prevB = bDown;
}

function loop() {
    handleInput();
    if (pendingFetch) {
        pendingFetch = false;
        fetchPicture();
        return;
    }
    if (!hasImage && dirty) {
        dirty = false;
        drawStatus(errText || "Press A to fetch picture", errText ? 0xF800 : 0xFFFF);
    }
}

pendingFetch = true;
m5stack.setLoop(loop);
console.log("webimg started");
