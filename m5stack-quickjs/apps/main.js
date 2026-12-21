// main.js - M5OS Storage Folder Launcher (the boot app)
//
// Reads folders and .js apps dynamically from /storage/apps/:
//   - Any directory under /storage/apps/<dir>/ becomes a folder on the menu.
//   - Any loose .js file directly under /storage/apps/ appears in "other".
//   - Inside an app: hold B for 1 second to return to the active folder.
//   - Controls: A = Open / Run   B = Up   C = Down

var PALETTE = [0x07E0, 0x07FF, 0xFFE0, 0xFD20, 0xF81F, 0xFFFF];
var ROWS = 6;
var folders = [];        // [{ name, color, items: [{ label, target }] }]
var openFolder = -1;     // -1 = home folder view, >= 0 = inside folders[openFolder]
var waitARelease = false;
var folderSel = 0;
var folderScroll = 0;
var itemSel = 0;
var itemScroll = 0;

var runningApp = null;
var appLoop = null;
var holdStart = -1;
var lastError = "";
var suppressB = false;
var battStat = { ok: false, level: -1, charging: false, full: false };
var lastBattPoll = -9999;

function refreshBattery(force) {
    var now = m5stack.millis();
    if (!force && (now - lastBattPoll) < 3000) return;
    lastBattPoll = now;
    try {
        var p = power.status();
        if (p && p.ok) battStat = p;
        else battStat.ok = false;
    } catch (e) {
        battStat.ok = false;
    }
}

function stripJs(name) {
    return name.slice(-3).toLowerCase() === ".js" ? name.slice(0, -3) : name;
}

function sortByName(a, b) {
    var an = a.toLowerCase(), bn = b.toLowerCase();
    return an < bn ? -1 : (an > bn ? 1 : 0);
}

function scanFolders() {
    var diskEnts = fs.list("apps") || [];
    var subdirs = [];
    var rootJs = [];

    for (var i = 0; i < diskEnts.length; i++) {
        var e = diskEnts[i];
        if (e.name.charAt(0) === ".") continue;
        if (e.dir) {
            subdirs.push(e.name);
        } else if (e.name.length > 3 && e.name.slice(-3).toLowerCase() === ".js") {
            rootJs.push(e.name);
        }
    }

    subdirs.sort(sortByName);
    rootJs.sort(sortByName);

    var built = [];
    for (var d = 0; d < subdirs.length; d++) {
        var sname = subdirs[d];
        var subEnts = fs.list("apps/" + sname) || [];
        var subFiles = [];
        for (var j = 0; j < subEnts.length; j++) {
            var se = subEnts[j];
            if (!se.dir && se.name.length > 3 && se.name.slice(-3).toLowerCase() === ".js") {
                subFiles.push(se.name);
            }
        }
        subFiles.sort(sortByName);
        var items = [];
        for (var k = 0; k < subFiles.length; k++) {
            items.push({ label: subFiles[k], target: sname + "/" + subFiles[k] });
        }
        built.push({
            name: sname,
            color: PALETTE[built.length % PALETTE.length],
            items: items
        });
    }

    if (rootJs.length > 0) {
        var rootItems = [];
        for (var r = 0; r < rootJs.length; r++) {
            rootItems.push({ label: rootJs[r], target: rootJs[r] });
        }
        built.push({
            name: subdirs.length ? "other" : "apps",
            color: PALETTE[built.length % PALETTE.length],
            items: rootItems
        });
    }

    folders = built;
    if (folderSel >= folders.length) folderSel = Math.max(0, folders.length - 1);
    if (openFolder >= folders.length) openFolder = -1;
}

function folderViewItems() {
    if (openFolder < 0 || openFolder >= folders.length) return [];
    return [{ label: ".. (Back to Folders)", back: true }].concat(folders[openFolder].items);
}

function backToMenu() {
    runningApp = null;
    appLoop = null;
    holdStart = -1;
    suppressB = true;
    scanFolders();
    refreshBattery(true);
}

function shellLoop() {
    if (runningApp && appLoop) {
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
        drawMenu();
        handleMenuButtons();
    }
}

m5stack.setLoop(shellLoop);
m5stack.setLoop = function (fn) {
    appLoop = fn;
};

function runApp(target) {
    lastError = "";
    runningApp = target;
    appLoop = null;
    var ok = m5stack.runApp(target.slice(-3).toLowerCase() === ".js" ? target : (target + ".js"));
    if (!ok || !appLoop) {
        console.log("App failed to start:", target);
        lastError = "Cannot run " + target;
        runningApp = null;
    }
}

// Export shell helpers onto globalThis so Web IDE / REPL /api/eval can launch
// and stop apps cleanly through the shell wrapper (preserves Hold-B menu exit).
globalThis.m5osRunApp = runApp;
globalThis.m5osBackToMenu = backToMenu;

function moveCursor(sel, scroll, len, delta) {
    if (len <= 0) return { sel: 0, scroll: 0 };
    var ns = (sel + delta + len) % len;
    var nsc = scroll;
    if (ns < nsc) nsc = ns;
    if (ns >= nsc + ROWS) nsc = ns - ROWS + 1;
    return { sel: ns, scroll: nsc };
}

var aHoldStart = -1;
var suppressA = false;

function handleMenuButtons() {
    var bPress = false;
    if (suppressB) {
        if (!buttons.isPressed(1)) suppressB = false;
    } else {
        bPress = buttons.wasPressed(1);
    }
    var aPress = false;
    if (suppressA) {
        if (!buttons.isPressed(0)) suppressA = false;
    } else if (openFolder >= 0) {
        if (buttons.isPressed(0)) {
            if (aHoldStart < 0) aHoldStart = m5stack.millis();
            else if (m5stack.millis() - aHoldStart >= 600) {
                aHoldStart = -1;
                suppressA = true;
                openFolder = -1;
                dirty = true;
                return;
            }
        } else if (aHoldStart >= 0) {
            aHoldStart = -1;
            aPress = true;
        }
    } else {
        aHoldStart = -1;
        aPress = buttons.wasPressed(0);
    }
    var cPress = buttons.wasPressed(2);

    if (openFolder < 0) {
        if (aPress && folders.length > 0) {
            openFolder = folderSel;
            waitARelease = true;
            itemSel = folders[openFolder].items.length > 0 ? 1 : 0;
            itemScroll = 0;
        } else if (bPress) {
            var r1 = moveCursor(folderSel, folderScroll, folders.length, -1);
            folderSel = r1.sel; folderScroll = r1.scroll;
        } else if (cPress) {
            var r2 = moveCursor(folderSel, folderScroll, folders.length, 1);
            folderSel = r2.sel; folderScroll = r2.scroll;
        }
    } else {
        if (waitARelease) {
            if (!buttons.isPressed(0)) waitARelease = false;
            aPress = false;
        }
        var items = folderViewItems();
        if (aPress && items.length > 0) {
            var it = items[itemSel];
            if (it.back) {
                openFolder = -1;
            } else {
                console.log("Launching", it.target);
                runApp(it.target);
            }
        } else if (bPress) {
            var r3 = moveCursor(itemSel, itemScroll, items.length, -1);
            itemSel = r3.sel; itemScroll = r3.scroll;
        } else if (cPress) {
            var r4 = moveCursor(itemSel, itemScroll, items.length, 1);
            itemSel = r4.sel; itemScroll = r4.scroll;
        }
    }
}

function drawBorder() {
    var c = 0x07FF;
    display.fillRect(0, 0, display.width, 2, c);
    display.fillRect(0, display.height - 2, display.width, 2, c);
    display.fillRect(0, 0, 2, display.height, c);
    display.fillRect(display.width - 2, 0, 2, display.height, c);
}

function drawFolderIcon(x, y, col) {
    display.fillRect(x, y + 2, 7, 2, col);
    display.fillRect(x, y + 4, 15, 9, col);
}

function clipText(s, maxChars) {
    if (s.length <= maxChars) return s;
    return s.substring(0, maxChars - 2) + "..";
}

function drawHeaderBattery() {
    refreshBattery(false);
    var bx = 283, by = 7, bw = 22, bh = 10;
    var ok = battStat && battStat.ok && battStat.level >= 0;
    var lvl = ok ? battStat.level : 0;
    var chg = ok && battStat.charging;
    var fillCol = !ok ? 0x528A : (lvl > 50 ? 0x07E0 : (lvl > 25 ? 0xFFE0 : 0xF800));
    var frameCol = chg ? 0x07FF : 0x7BEF;
    var pctStr = ok ? (lvl + "%") : "--%";
    var pctCol = chg ? 0x07FF : (ok ? fillCol : 0x7BEF);

    display.setText(280 - pctStr.length * 5, 9, pctStr, pctCol);
    display.drawLine(bx, by, bx + bw - 1, by, frameCol);
    display.drawLine(bx, by + bh - 1, bx + bw - 1, by + bh - 1, frameCol);
    display.drawLine(bx, by, bx, by + bh - 1, frameCol);
    display.drawLine(bx + bw - 1, by, bx + bw - 1, by + bh - 1, frameCol);
    display.fillRect(bx + bw, by + 3, 2, 4, frameCol);

    if (ok) {
        var fw = Math.round((lvl * (bw - 4)) / 100);
        if (fw > 0) display.fillRect(bx + 2, by + 2, fw, bh - 4, fillCol);
        if (chg && !battStat.full) {
            // Subtle white '+' indicator inside the battery bar while charging
            display.fillRect(bx + 9, by + 4, 4, 2, 0xFFFF);
            display.fillRect(bx + 10, by + 3, 2, 4, 0xFFFF);
        }
    }
}

function drawMenu() {
    display.clear(0x0000);
    display.setTextSize(1);
    drawBorder();

    var clockStr = menuClock();
    var title = (openFolder < 0)
        ? "M5OS - /storage/apps"
        : ("M5OS / " + folders[openFolder].name);
    display.setText(10, 9, clipText(title, 26), 0x07FF);
    display.setText(252 - clockStr.length * 5, 9, clockStr, 0xFFE0);
    drawHeaderBattery();
    display.drawLine(6, 23, display.width - 7, 23, 0x07FF);

    if (folders.length === 0) {
        display.setText(14, 90, "No apps found in /storage/apps", 0xFFE0);
    } else if (openFolder < 0) {
        var fend = Math.min(folderScroll + ROWS, folders.length);
        for (var i = folderScroll; i < fend; i++) {
            var f = folders[i];
            var yy = 32 + (i - folderScroll) * 24;
            var isSel = (i === folderSel);
            if (isSel) display.fillRect(10, yy - 3, 300, 19, 0x07E0);

            drawFolderIcon(16, yy - 1, isSel ? 0x0000 : f.color);
            display.setText(38, yy + 2, f.name + "/", isSel ? 0x0000 : 0xFFFF);
            var cnt = f.items.length + (f.items.length === 1 ? " app" : " apps");
            display.setText(display.width - 16 - cnt.length * 5, yy + 2, cnt, isSel ? 0x0000 : 0x7BEF);
        }

        if (!lastError) {
            var preview = [];
            var fit = folders[folderSel].items;
            for (var p = 0; p < fit.length && p < 5; p++) {
                preview.push(stripJs(fit[p].label));
            }
            var pstr = fit.length ? (preview.join(", ") + (fit.length > 5 ? ", ..." : "")) : "(empty folder)";
            display.setText(12, 180, clipText("-> " + pstr, 58), 0x7BEF);
        }
    } else {
        var items = folderViewItems();
        var iend = Math.min(itemScroll + ROWS, items.length);
        for (var j = itemScroll; j < iend; j++) {
            var it = items[j];
            var y2 = 32 + (j - itemScroll) * 24;
            var selRow = (j === itemSel);
            if (selRow) display.fillRect(10, y2 - 3, 300, 19, 0x07E0);

            var col = selRow ? 0x0000 : (it.back ? 0xFFE0 : 0x07FF);
            var text = it.back ? it.label : (j + ". " + it.label);
            display.setText(16, y2 + 2, clipText(text, 54), col);
        }
        var pg = (itemSel + 1) + "/" + items.length;
        display.setText(display.width - 12 - pg.length * 5, 180, pg, 0x7BEF);
    }

    if (lastError) display.setText(12, 180, clipText(lastError, 58), 0xF800);

    display.drawLine(6, 192, display.width - 7, 192, 0x2104);
    display.setText(12, 199, openFolder < 0 ? "A:Open  B:Up  C:Down" : "A:Run/Back  B:Up  C:Down", 0xFFE0);
    var ip = wifi.ip();
    var ipText = ip
        ? ("IP: " + ip + " | m5fire.local | AP: 192.168.4.1")
        : "WiFi: offline | AP: 192.168.4.1";
    display.setText(12, 220, ipText, ip ? 0x07E0 : 0xFD20);
    display.flush();
}

function p2(v) { return v < 10 ? "0" + v : "" + v; }

function menuClock() {
    var n = time.now();
    if (n.y < 2020) return "----/--/-- --:--:--";
    return n.y + "-" + p2(n.mo) + "-" + p2(n.d) + " " +
           p2(n.h) + ":" + p2(n.mi) + ":" + p2(n.s);
}

scanFolders();
console.log("M5OS menu booting...", folders.length, "folders");
console.log("Display:", display.width, "x", display.height);

var _bootApp = settings.get("bootApp");
if (typeof _bootApp === "string" && _bootApp.length) {
    console.log("bootApp:", _bootApp);
    runApp(_bootApp);
}
