// sd.js — microSD file browser & text preview
//
// Because the M5Stack Fire shares SPI2 (SCK/MOSI) between LCD and microSD,
// each SD operation briefly mounts /sd, reads, and immediately unmounts so
// the display stays live and responsive.
//
// Controls:
//   Browser: A = Open / Remount   B tap = Up    C = Down    Hold B = Menu
//   Viewer:  A = Back to folder   B tap = Scroll Up  C = Scroll Down

var cwd = "";          // relative to /sd ("" = root)
var entries = [];      // [{ name, dir, size, parent? }]
var sel = 0;
var scroll = 0;
var ROWS = 9;
var sdInfo = null;     // { totalMB, freeMB } | null
var errMsg = "";

var viewMode = false;
var imgMode = false;
var imgMeta = "";
var viewName = "";
var viewLines = [];
var viewTop = 0;
var VIEW_ROWS = 12;

function isImageName(name) {
    var low = name.toLowerCase();
    return /\.(jpg|jpeg|png|bmp|gif)$/.test(low);
}

var bDownAt = -1;
var prevB = false;

function withSD(fn) {
    if (!sd.mount()) {
        errMsg = "No SD card or mount failed";
        return null;
    }
    errMsg = "";
    try {
        return fn();
    } finally {
        sd.unmount();
    }
}

function fmtSize(bytes) {
    if (bytes < 1024) return bytes + " B";
    if (bytes < 1024 * 1024) return (bytes / 1024).toFixed(1) + " KB";
    return (bytes / (1024 * 1024)).toFixed(1) + " MB";
}

function loadDir(path) {
    cwd = path || "";
    sel = 0;
    scroll = 0;
    var res = withSD(function () {
        sdInfo = sd.info();
        return sd.list(cwd);
    });
    if (!res) {
        entries = [];
        return;
    }
    res.sort(function (a, b) {
        if (a.dir !== b.dir) return a.dir ? -1 : 1;
        var an = a.name.toLowerCase(), bn = b.name.toLowerCase();
        return an < bn ? -1 : (an > bn ? 1 : 0);
    });
    entries = cwd ? [{ name: "..", dir: true, size: 0, parent: true }].concat(res) : res;
}

function openImage(entry) {
    var rel = cwd ? (cwd + "/" + entry.name) : entry.name;
    display.clear(0x0000);
    display.setTextSize(1);
    display.setText(14, 108, "Loading " + clipText(entry.name, 36) + "...", 0xFFE0);
    display.flush();

    display.clear(0x0000);
    var res = withSD(function () {
        return display.drawImage("/sd/" + rel, 0, 24, 320, 190);
    });
    if (!res || !res.ok) {
        errMsg = (res && res.error) ? res.error : (errMsg || "Image load failed");
        return;
    }
    viewName = entry.name;
    imgMeta = res.w + "x" + res.h + " (" + fmtSize(entry.size) + ")";
    imgMode = true;
    viewMode = false;

    display.fillRect(0, 0, 320, 22, 0x0000);
    display.setText(8, 7, clipText(viewName, 36), 0x07FF);
    display.setText(display.width - 8 - imgMeta.length * 5, 7, imgMeta, 0x07E0);
    display.drawLine(0, 22, 319, 22, 0x07FF);
    display.fillRect(0, 215, 320, 25, 0x0000);
    display.drawLine(0, 215, 319, 215, 0x2104);
    display.setText(10, 222, "A:Back  HoldB:Menu", 0xFFE0);
    display.flush();
}

function openFile(entry) {
    if (isImageName(entry.name)) {
        openImage(entry);
        return;
    }
    if (entry.size > 32768) {
        viewName = entry.name;
        viewLines = [
            "Size: " + fmtSize(entry.size),
            "",
            "Preview skipped (>32 KB)."
        ];
        viewTop = 0;
        viewMode = true;
        return;
    }
    var rel = cwd ? (cwd + "/" + entry.name) : entry.name;
    var txt = withSD(function () { return sd.readText(rel); });
    if (txt === null) {
        errMsg = "Read failed: " + entry.name;
        return;
    }
    viewName = entry.name;
    viewLines = [];
    var rawLines = txt.replace(/\r/g, "").split("\n");
    for (var i = 0; i < rawLines.length; i++) {
        var line = rawLines[i].replace(/[^\x20-\x7E]/g, ".");
        if (line.length === 0) {
            viewLines.push("");
            continue;
        }
        for (var p = 0; p < line.length; p += 58) {
            viewLines.push(line.substring(p, p + 58));
        }
    }
    if (viewLines.length === 0) viewLines = ["(empty file)"];
    viewTop = 0;
    viewMode = true;
}

function activateSelected() {
    if (errMsg || entries.length === 0) {
        loadDir(cwd);
        return;
    }
    var e = entries[sel];
    if (e.parent) {
        var idx = cwd.lastIndexOf("/");
        loadDir(idx >= 0 ? cwd.substring(0, idx) : "");
    } else if (e.dir) {
        loadDir(cwd ? (cwd + "/" + e.name) : e.name);
    } else {
        openFile(e);
    }
}

function moveSel(delta) {
    if (entries.length === 0) return;
    sel = (sel + delta + entries.length) % entries.length;
    if (sel < scroll) scroll = sel;
    if (sel >= scroll + ROWS) scroll = sel - ROWS + 1;
}

function handleInput() {
    if (buttons.wasPressed(0)) {
        if (imgMode) { imgMode = false; return; }
        if (viewMode) viewMode = false;
        else activateSelected();
    }
    if (imgMode) return;
    var bDown = buttons.isPressed(1);
    if (bDown && !prevB) {
        bDownAt = m5stack.millis();
    } else if (!bDown && prevB) {
        if (bDownAt >= 0 && m5stack.millis() - bDownAt < 650) {
            if (viewMode) {
                if (viewTop > 0) viewTop--;
            } else {
                moveSel(-1);
            }
        }
        bDownAt = -1;
    }
    prevB = bDown;
    if (buttons.wasPressed(2)) {
        if (viewMode) {
            var maxTop = Math.max(0, viewLines.length - VIEW_ROWS);
            if (viewTop < maxTop) viewTop++;
        } else {
            moveSel(1);
        }
    }
}

function clipText(s, maxChars) {
    if (s.length <= maxChars) return s;
    return s.substring(0, maxChars - 2) + "..";
}

function drawBrowser() {
    var title = "SD: /" + (cwd || "");
    display.setText(10, 8, clipText(title, 38), 0x07FF);
    if (sdInfo) {
        var stat = sdInfo.freeMB + "/" + sdInfo.totalMB + "MB";
        display.setText(display.width - 10 - stat.length * 5, 8, stat, 0x07E0);
    }
    display.drawLine(6, 22, 313, 22, 0x07FF);

    if (errMsg) {
        display.setText(14, 70, errMsg, 0xF800);
        display.setText(14, 92, "Insert FAT32 card & press A", 0xFFE0);
    } else if (entries.length === 0) {
        display.setText(14, 70, "(empty directory)", 0x7BEF);
    } else {
        var end = Math.min(scroll + ROWS, entries.length);
        for (var i = scroll; i < end; i++) {
            var y = 30 + (i - scroll) * 19;
            var e = entries[i];
            var isSel = (i === sel);
            if (isSel) display.fillRect(8, y - 3, 304, 16, 0x07E0);

            var nameCol = isSel ? 0x0000 : (e.dir ? 0xFFE0 : 0xFFFF);
            var tagCol = isSel ? 0x0000 : 0x7BEF;
            var label = (e.dir && !e.parent ? "[D] " : "") + e.name;
            display.setText(14, y, clipText(label, 42), nameCol);

            var right = e.parent ? "UP" : (e.dir ? "DIR" : fmtSize(e.size));
            display.setText(display.width - 14 - right.length * 5, y, right, tagCol);
        }
        var pageInfo = (sel + 1) + "/" + entries.length;
        display.setText(display.width - 10 - pageInfo.length * 5, 204, pageInfo, 0x7BEF);
    }

    display.drawLine(6, 214, 313, 214, 0x2104);
    display.setText(10, 222, "A:Open/Retry  B:Up  C:Down  HoldB:Menu", 0xFFE0);
}

function drawViewer() {
    display.setText(10, 8, clipText(viewName, 44), 0x07FF);
    var pos = (viewTop + 1) + "/" + viewLines.length;
    display.setText(display.width - 10 - pos.length * 5, 8, pos, 0x7BEF);
    display.drawLine(6, 22, 313, 22, 0x07FF);

    var end = Math.min(viewTop + VIEW_ROWS, viewLines.length);
    for (var i = viewTop; i < end; i++) {
        var y = 30 + (i - viewTop) * 14;
        display.setText(10, y, viewLines[i], 0xFFFF);
    }

    display.drawLine(6, 214, 313, 214, 0x2104);
    display.setText(10, 222, "A:Back  B:Up  C:Down  HoldB:Menu", 0xFFE0);
}

function loop() {
    handleInput();
    if (imgMode) return;
    display.clear(0x0000);
    display.setTextSize(1);
    if (viewMode) drawViewer();
    else drawBrowser();
    display.flush();
}

loadDir("");
m5stack.setLoop(loop);
console.log("sd browser started");
