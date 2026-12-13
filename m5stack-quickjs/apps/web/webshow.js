// webshow.js — random content from the web, shown as a slideshow
//
// Sources (all HTTPS, no API keys):
//   quotable.io        — random quotes
//   numbersapi.com     — random number trivia
//   catfact.ninja      — cat facts
//   uselessfacts...    — useless facts
// Each slide auto-advances after 6.5 s; the LED bar sweeps as progress.
// Recent items are cached (webshow.json) so it still works offline.
//
// Buttons: A = next item now   hold B = menu

neopixel.setup(15, 10, 100);

var SOURCES = [
    {
        name: "quotes",
        url: "https://api.quotable.io/quotes/random",
        pick: function (d) {
            var q = (d && d.length) ? d[0] : d;
            if (!q || !q.content) return null;
            var a = q.author;
            if (a && typeof a === "object") a = a.name;
            return { text: q.content, by: a || "unknown" };
        },
    },
    {
        name: "numbers",
        url: "https://numbersapi.com/random/trivia?json",
        pick: function (d) {
            return (d && d.text) ? { text: d.text, by: "number trivia" } : null;
        },
    },
    {
        name: "cats",
        url: "https://catfact.ninja/fact",
        pick: function (d) {
            return (d && d.fact) ? { text: d.fact, by: "cat fact" } : null;
        },
    },
    {
        name: "useless",
        url: "https://uselessfacts.jsph.pl/api/v2/facts/random",
        pick: function (d) {
            return (d && d.text) ? { text: d.text, by: "useless fact" } : null;
        },
    },
];

var SLIDE_MS = 6500;
var items = [];        // cache (newest first)
var cur = null;        // {text, by}
var tSlide = 0;
var busy = false;
var fails = 0;

function loadCache() {
    var txt = fs.readText("webshow.json");
    if (txt) {
        try {
            var a = JSON.parse(txt);
            if (a && a.length) items = a;
        } catch (e) {}
    }
}

function saveCache() {
    if (items.length > 12) items = items.slice(0, 12);
    fs.writeText("webshow.json", JSON.stringify(items));
}

function showItem(it) {
    cur = it;
    tSlide = m5stack.millis();
    items.unshift(it);
    saveCache();
}

function fetchNext() {
    if (busy) return;
    busy = true;
    var src = SOURCES[Math.floor(Math.random() * SOURCES.length)];
    var r = net.getJSON(src.url, 9000);
    busy = false;
    if (r.ok && r.data) {
        try {
            var it = src.pick(r.data);
            if (it && it.text) {
                fails = 0;
                showItem(it);
                return;
            }
        } catch (e) {}
    }
    fails++;
    // Offline / failed: fall back to cache (or keep the current slide).
    if (items.length && fails > 2) {
        cur = items[Math.floor(Math.random() * items.length)];
        tSlide = m5stack.millis();
    } else if (!cur) {
        cur = { text: "Waiting for first fetch... (need Wi-Fi)", by: "webshow" };
        tSlide = m5stack.millis();
    }
}

loadCache();
fetchNext();

function wrap(text, width) {
    var words = String(text).split(/\s+/);
    var lines = [], line = "";
    for (var i = 0; i < words.length; i++) {
        if ((line + " " + words[i]).trim().length > width) {
            if (line) lines.push(line);
            line = words[i];
        } else {
            line = line ? line + " " + words[i] : words[i];
        }
    }
    if (line) lines.push(line);
    return lines;
}

function loop() {
    var now = m5stack.millis();
    if (buttons.wasPressed(0)) fetchNext();
    if (!cur || now - tSlide > SLIDE_MS) fetchNext();

    var age = now - tSlide;
    var prog = Math.min(1, age / SLIDE_MS);

    // Slide-in: first 350 ms shift from the right
    var xoff = age < 350 ? Math.round((1 - age / 350) * 50) : 0;

    display.clear(0x0000);
    display.setText(10, 6, "WEBSHOW — random from the web", 0x07FF);
    display.drawLine(8, 22, 312, 22, 0x07FF);

    if (cur) {
        var lines = wrap(cur.text, 36);
        var y = 40;
        for (var j = 0; j < lines.length && j < 9; j++) {
            display.setText(12 + xoff, y + j * 15, lines[j], 0xFFFF);
        }
        var byY = Math.min(200, y + Math.min(lines.length, 9) * 15 + 6);
        display.setText(12, byY, "— " + cur.by, 0xFFE0);
    }

    // Progress bar + LED sweep
    display.fillRect(10, 222, 300, 6, 0x2104);
    display.fillRect(10, 222, Math.round(300 * prog), 6, 0x07E0);
    neopixel.clear();
    var lit = Math.round(prog * 10);
    for (var k = 0; k < lit; k++) neopixel.setPixel(k, 0, 50, 110);
    neopixel.show();

    display.setText(10, 232 - 12, "A: next   hold B: menu", 0x7BEF);
    display.flush();
}

m5stack.setLoop(loop);
console.log("webshow started");
