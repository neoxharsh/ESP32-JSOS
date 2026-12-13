// cryptobench.js — Known-Answer Tests & hardware crypto benchmark (mbedtls)
import { drawHeader, drawFooter, drawBar } from "ui";

var results = [];
function test(name, fn) {
    var t0 = m5stack.millis();
    try {
        var ok = !!fn();
        var dt = m5stack.millis() - t0;
        results.push({ name: name, ok: ok, ms: dt });
        console.log((ok ? "PASS " : "FAIL ") + name + " (" + dt + "ms)");
    } catch (e) {
        results.push({ name: name, ok: false, err: String(e) });
        console.log("ERR  " + name + ": " + e);
    }
}

function runSuite() {
    results = [];
    test("SHA-256 ('abc')", function () {
        return crypto.sha256("abc") === "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    });
    test("HMAC-SHA256", function () {
        var h = crypto.hmacSha256("key", "The quick brown fox jumps over the lazy dog");
        return h === "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8";
    });
    test("Base64 + URL-safe", function () {
        var enc = crypto.base64Encode("M5Stack QuickJS?", true);
        return enc.indexOf("=") < 0 && crypto.base64Decode(enc, true) === "M5Stack QuickJS?";
    });
    test("AES-256-GCM roundtrip", function () {
        var key = crypto.randomBytes(32);
        var iv = crypto.randomBytes(12);
        var ct = crypto.aesEncrypt(key, iv, "Secret Sensor Data #42");
        var pt = crypto.aesDecrypt(key, iv, ct, true);
        return pt === "Secret Sensor Data #42";
    });
    test("AES-GCM tamper reject", function () {
        var key = crypto.randomBytes(16);
        var iv = crypto.randomBytes(12);
        var ct = crypto.aesEncrypt(key, iv, "hello");
        ct[0] ^= 0xFF;
        try { crypto.aesDecrypt(key, iv, ct, true); return false; }
        catch (e) { return true; }
    });
    test("TOTP RFC6238 vector", function () {
        return crypto.totp("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", 59, 8, 30) === "94287082";
    });
    test("UUID + randomFloat/Int", function () {
        var u = crypto.randomUUID();
        var rb = crypto.randomBytes(64);
        var rf = crypto.randomFloat(10, 20);
        var ri = crypto.randomInt(1, 6);
        return u.length === 36 && u[14] === "4" && rb.length === 64 &&
               rf >= 10 && rf < 20 && ri >= 1 && ri <= 6;
    });
}

runSuite();

function drawScreen() {
    var pass = 0;
    for (var i = 0; i < results.length; i++) if (results[i].ok) pass++;
    display.clear(display.BLACK);
    drawHeader("CRYPTO SELF-TEST", pass + "/" + results.length);
    display.setTextSize(1);
    for (var j = 0; j < results.length; j++) {
        var r = results[j];
        var y = 34 + j * 22;
        display.setText(12, y, r.ok ? "[PASS]" : "[FAIL]", r.ok ? display.GREEN : display.RED);
        display.setText(62, y, r.name, display.WHITE);
        if (r.ms !== undefined) display.setText(260, y, r.ms + " ms", display.CYAN);
    }
    drawBar(12, 196, 296, 14, Math.round((pass * 100) / (results.length || 1)), pass === results.length ? display.GREEN : display.RED);
    drawFooter("A:Re-run  B(hold):Exit");
    display.flush();
}

drawScreen();
m5stack.setLoop(function () {
    if (buttons.wasPressed(buttons.keys.KEY_A)) {
        runSuite();
        drawScreen();
    }
});
