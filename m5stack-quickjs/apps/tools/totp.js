// totp.js — Hardware 2FA Authenticator using crypto.totp + NeoPixel countdown
import { drawHeader, drawFooter, drawBar, rgb565 } from "ui";

var ACCOUNTS = [
    { name: "Demo GitHub",   secret: "JBSWY3DPEHPK3PXP" },
    { name: "RFC6238 Test",  secret: "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ" },
    { name: "Home Lab",      secret: "MFRGGZDFMZTWQ2LK" }
];
var idx = 0, lastSec = -1;

m5stack.setLoop(function () {
    if (buttons.wasPressed(buttons.keys.KEY_A)) { idx = (idx + 1) % ACCOUNTS.length; lastSec = -1; }
    if (buttons.wasPressed(buttons.keys.KEY_C)) { idx = (idx + ACCOUNTS.length - 1) % ACCOUNTS.length; lastSec = -1; }

    var ep = time.epoch();
    if (ep === lastSec) return;
    lastSec = ep;

    var acc = ACCOUNTS[idx];
    var rem = 30 - (ep % 30);
    var pct = Math.round((rem * 100) / 30);
    var code = crypto.totp(acc.secret, ep, 6, 30);
    var fmt = code.slice(0, 3) + " " + code.slice(3);
    var urg = rem <= 6 ? display.RED : (rem <= 12 ? display.YELLOW : display.GREEN);

    neopixel.setup(15, 10, 40);
    if (rem <= 6) neopixel.progress(pct, 255, 40, 40, 6, 0, 0);
    else          neopixel.progress(pct, 20, 210, 120, 4, 8, 12);

    display.clear(display.BLACK);
    drawHeader("2FA AUTHENTICATOR", (idx + 1) + "/" + ACCOUNTS.length);

    display.setTextSize(2);
    display.setText(16, 42, acc.name, display.CYAN);

    display.fillRect(16, 76, 288, 64, 0x1084);
    display.setTextSize(4);
    display.setText(58, 92, fmt, urg);

    display.setTextSize(1);
    display.setText(16, 152, "Time remaining: " + rem + "s   " + time.now(), display.WHITE);
    drawBar(16, 168, 288, 16, pct, urg);

    display.setText(16, 196, ep < 100000 ? "Wait for NTP time sync for live codes" : "Epoch: " + ep, rgb565(160, 170, 190));
    drawFooter("A:Next  C:Prev  B(hold):Exit");
    display.flush();
});

console.log("totp authenticator started");
