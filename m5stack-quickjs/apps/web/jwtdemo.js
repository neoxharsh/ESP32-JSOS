// jwtdemo.js — HS256 JWT token signer & verifier using hardware crypto
import { drawHeader, drawFooter } from "ui";

function signJWT(payloadObj, secret) {
    var h = crypto.base64Encode(JSON.stringify({ alg: "HS256", typ: "JWT" }), true);
    var p = crypto.base64Encode(JSON.stringify(payloadObj), true);
    var body = h + "." + p;
    var sigBytes = crypto.hmacSha256(secret, body, "bytes");
    var sig = crypto.base64Encode(sigBytes, true);
    return body + "." + sig;
}

function verifyJWT(token, secret) {
    var parts = token.split(".");
    if (parts.length !== 3) return { ok: false, error: "bad parts" };
    var expect = crypto.base64Encode(crypto.hmacSha256(secret, parts[0] + "." + parts[1], "bytes"), true);
    if (expect !== parts[2]) return { ok: false, error: "bad signature" };
    return { ok: true, payload: JSON.parse(crypto.base64Decode(parts[1], true)) };
}

var SECRET = "m5fire-device-secret";
var lastEpoch = -1, tampered = false;

function refresh() {
    var ep = time.epoch();
    var tok = signJWT({ sub: "m5fire", iat: ep, uid: crypto.randomUUID().slice(0, 8) }, SECRET);
    var checkTok = tampered ? (tok.slice(0, -1) + (tok.slice(-1) === "A" ? "B" : "A")) : tok;
    var ver = verifyJWT(checkTok, SECRET);

    display.clear(display.BLACK);
    drawHeader("HS256 JWT SIGN/VERIFY", ver.ok ? "VALID" : "REJECT");
    display.setTextSize(1);
    display.setText(10, 32, "Signed Token (" + checkTok.length + " chars):", display.CYAN);
    for (var i = 0; i < 4; i++) {
        var line = checkTok.slice(i * 48, (i + 1) * 48);
        if (line) display.setText(10, 48 + i * 14, line, display.WHITE);
    }
    display.setText(10, 118, "Verification: " + (ver.ok ? "SIGNATURE OK" : ("FAILED (" + ver.error + ")")), ver.ok ? display.GREEN : display.RED);
    if (ver.ok) {
        display.setText(10, 136, "Payload: " + JSON.stringify(ver.payload), display.YELLOW);
    }
    display.setText(10, 166, "Mode: " + (tampered ? "TAMPERED" : "GENUINE"), tampered ? display.RED : display.GREEN);
    drawFooter("A:New Token  C:Toggle Tamper  B(hold):Exit");
    display.flush();
    console.log("JWT verified:", ver.ok, "len:", checkTok.length);
}

refresh();
m5stack.setLoop(function () {
    if (buttons.wasPressed(buttons.keys.KEY_A)) refresh();
    if (buttons.wasPressed(buttons.keys.KEY_C)) { tampered = !tampered; refresh(); }
});
