// /storage/lib/math.js — Vectors, 3D transforms, easing, and stats for M5OS apps

export function clamp(v, lo, hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

export function lerp(a, b, t) {
    return a + (b - a) * t;
}

export function mapRange(v, inLo, inHi, outLo, outHi) {
    return outLo + ((v - inLo) * (outHi - outLo)) / (inHi - inLo || 1);
}

export function deg2rad(d) { return d * 0.017453292519943295; }
export function rad2deg(r) { return r * 57.29577951308232; }

export function vec3(x, y, z) { return [x || 0, y || 0, z || 0]; }
export function add3(a, b) { return [a[0] + b[0], a[1] + b[1], a[2] + b[2]]; }
export function sub3(a, b) { return [a[0] - b[0], a[1] - b[1], a[2] - b[2]]; }
export function dot3(a, b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

export function cross3(a, b) {
    return [
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0]
    ];
}

export function norm3(v) {
    var m = Math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) || 1;
    return [v[0] / m, v[1] / m, v[2] / m];
}

export function rotX(v, a) {
    var c = Math.cos(a), s = Math.sin(a);
    return [v[0], v[1] * c - v[2] * s, v[1] * s + v[2] * c];
}

export function rotY(v, a) {
    var c = Math.cos(a), s = Math.sin(a);
    return [v[0] * c + v[2] * s, v[1], -v[0] * s + v[2] * c];
}

export function rotZ(v, a) {
    var c = Math.cos(a), s = Math.sin(a);
    return [v[0] * c - v[1] * s, v[0] * s + v[1] * c, v[2]];
}

export function project3D(v, cx, cy, fov, camZ) {
    var z = (camZ || 3.4) + v[2];
    if (z < 0.2) z = 0.2;
    var k = (fov || 220) / z;
    return [Math.round(cx + v[0] * k), Math.round(cy - v[1] * k), z];
}

export function stats(arr) {
    if (!arr || !arr.length) return { count: 0, min: 0, max: 0, sum: 0, mean: 0, std: 0 };
    var mn = arr[0], mx = arr[0], sum = 0;
    for (var i = 0; i < arr.length; i++) {
        var v = arr[i];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
        sum += v;
    }
    var mean = sum / arr.length;
    var sq = 0;
    for (var j = 0; j < arr.length; j++) {
        var d = arr[j] - mean;
        sq += d * d;
    }
    return {
        count: arr.length,
        min: mn,
        max: mx,
        sum: sum,
        mean: mean,
        std: Math.sqrt(sq / arr.length)
    };
}

export function easeInOutQuad(t) {
    return t < 0.5 ? 2 * t * t : 1 - Math.pow(-2 * t + 2, 2) / 2;
}
