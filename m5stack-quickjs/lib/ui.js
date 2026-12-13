// /storage/lib/ui.js — Reusable 320x240 display widgets for M5OS apps

export function rgb565(r, g, b) {
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | ((b & 0xF8) >> 3);
}

export function drawHeader(title, rightText, bg, fg) {
    display.fillRect(0, 0, 320, 22, bg !== undefined ? bg : 0x1084);
    display.fillRect(0, 22, 320, 1, 0x39E7);
    display.setTextSize(1);
    display.setText(8, 7, title, fg !== undefined ? fg : display.CYAN);
    if (rightText) {
        var rw = rightText.length * 6;
        display.setText(312 - rw, 7, rightText, display.WHITE);
    }
}

export function drawFooter(hint, bg, fg) {
    display.fillRect(0, 221, 320, 19, bg !== undefined ? bg : 0x1084);
    display.fillRect(0, 220, 320, 1, 0x39E7);
    display.setTextSize(1);
    display.setText(8, 227, hint, fg !== undefined ? fg : 0xBDF7);
}

export function drawBar(x, y, w, h, pct, fg, bg, border) {
    var p = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    display.fillRect(x, y, w, h, bg !== undefined ? bg : 0x18E3);
    var fw = Math.round(((w - 2) * p) / 100);
    if (fw > 0) display.fillRect(x + 1, y + 1, fw, h - 2, fg !== undefined ? fg : display.GREEN);
    var bc = border !== undefined ? border : 0x5AEB;
    display.drawLine(x, y, x + w - 1, y, bc);
    display.drawLine(x, y + h - 1, x + w - 1, y + h - 1, bc);
    display.drawLine(x, y, x, y + h - 1, bc);
    display.drawLine(x + w - 1, y, x + w - 1, y + h - 1, bc);
}

export function drawSparkline(x, y, w, h, arr, color, minV, maxV) {
    display.fillRect(x, y, w, h, 0x0841);
    display.drawLine(x, y + h - 1, x + w - 1, y + h - 1, 0x39E7);
    if (!arr || arr.length < 2) return;
    var lo = minV !== undefined ? minV : arr[0];
    var hi = maxV !== undefined ? maxV : arr[0];
    if (minV === undefined || maxV === undefined) {
        for (var i = 1; i < arr.length; i++) {
            if (minV === undefined && arr[i] < lo) lo = arr[i];
            if (maxV === undefined && arr[i] > hi) hi = arr[i];
        }
    }
    var span = hi - lo;
    if (span <= 0) span = 1;
    var c = color !== undefined ? color : display.CYAN;
    var n = arr.length;
    var px = x, py = y + h - 2;
    for (var k = 0; k < n; k++) {
        var sx = x + Math.round((k * (w - 1)) / (n - 1));
        var norm = (arr[k] - lo) / span;
        if (norm < 0) norm = 0;
        if (norm > 1) norm = 1;
        var sy = y + h - 2 - Math.round(norm * (h - 4));
        if (k > 0) display.drawLine(px, py, sx, sy, c);
        px = sx;
        py = sy;
    }
}
