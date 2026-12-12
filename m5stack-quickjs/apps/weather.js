// weather.js — current weather + 3-day forecast (Open-Meteo, no API key)
//
// Default city: Vadodara, Gujarat (22.3072 N, 73.1812 E) — override via
// settings keys weatherLat / weatherLon / weatherName (web configurator).
// HTTPS via net.getJSON; results cached to weather.json for offline use.
// The LED bar glows in the current temperature's color.
//
// Buttons: A = refresh now   hold B = menu

var LAT = settings.get("weatherLat"); if (typeof LAT !== "number") LAT = 22.3072;
var LON = settings.get("weatherLon"); if (typeof LON !== "number") LON = 73.1812;
var CITY = settings.get("weatherName"); if (typeof CITY !== "string" || !CITY) CITY = "Vadodara";

neopixel.setup(15, 10, 120);

// WMO weather codes -> [label, RGB565 color]
var WMO = {
    0:  ["Clear sky",        0xFFD500],
    1:  ["Mainly clear",     0xFFE000],
    2:  ["Partly cloudy",    0xFFCC00],
    3:  ["Overcast",         0xAAAAAA],
    45: ["Fog",              0xCCCCCC],
    48: ["Rime fog",         0xBBBBBB],
    51: ["Light drizzle",    0x66AAFF],
    53: ["Drizzle",          0x5599FF],
    55: ["Heavy drizzle",    0x4488FF],
    61: ["Light rain",       0x3377FF],
    63: ["Rain",             0x2266FF],
    65: ["Heavy rain",       0x1155FF],
    71: ["Light snow",       0xEEEEFF],
    73: ["Snow",             0xDDDDFF],
    75: ["Heavy snow",       0xCCCCCC],
    80: ["Rain showers",     0x3388FF],
    81: ["Showers",          0x2277FF],
    82: ["Violent showers",  0x1166FF],
    95: ["Thunderstorm",     0xAA44FF],
    96: ["T-storm + hail",   0x9933FF],
    99: ["T-storm + hail",   0x8822FF],
};
function wmo(code) { return WMO[code] || ["—", 0x888888]; }

function tempColor(t) {
    if (t <= 10) return 0x3399FF;   // cold blue
    if (t <= 20) return 0x33CCFF;
    if (t <= 28) return 0x33DD88;   // mild green
    if (t <= 34) return 0xFFCC33;   // warm amber
    if (t <= 40) return 0xFF8833;
    return 0xFF3322;                // hot red
}

var state = "loading";   // loading | ok | cached | error
var data = null;
var errMsg = "";
var lastFetch = 0;
var FETCH_MS = 15 * 60 * 1000;   // auto-refresh every 15 min

function loadCache() {
    var txt = fs.readText("weather.json");
    if (txt) {
        try { data = JSON.parse(txt); state = "cached"; } catch (e) {}
    }
}

function fetchWeather() {
    state = "loading";
    var url = "https://api.open-meteo.com/v1/forecast" +
        "?latitude=" + LAT + "&longitude=" + LON +
        "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m" +
        "&daily=weather_code,temperature_2m_max,temperature_2m_min" +
        "&timezone=auto&forecast_days=3";
    var r = net.getJSON(url, 12000);
    lastFetch = m5stack.millis();
    if (r.ok && r.data && r.data.current) {
        data = r.data;
        state = "ok";
        fs.writeText("weather.json", JSON.stringify(data));
        console.log("weather OK:", Math.round(r.data.current.temperature_2m) + "C",
                    wmo(r.data.current.weather_code)[0]);
    } else {
        errMsg = r.error || ("HTTP " + r.status);
        if (!data) state = "error";
        console.log("weather fetch failed:", errMsg);
    }
}

loadCache();
fetchWeather();

var DAYS = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"];

function loop() {
    var now = m5stack.millis();
    if (buttons.wasPressed(0)) fetchWeather();
    if (state !== "loading" && now - lastFetch > FETCH_MS) fetchWeather();

    display.clear(0x0000);

    if (!data) {
        display.setText(30, 90, state === "loading" ? "Fetching weather..." : "No weather data", 0x07FF);
        if (state === "error") {
            display.setText(30, 110, errMsg, 0xF800);
            display.setText(30, 130, "A: retry", 0xFFE0);
        }
        display.flush();
        return;
    }

    var c = data.current;
    var info = wmo(c.weather_code);
    var t = c.temperature_2m;

    // LED bar = temperature color
    var col = tempColor(t);
    var r5 = ((col >> 11) & 0x1F) << 3, g5 = ((col >> 5) & 0x3F) << 2, b5 = (col & 0x1F) << 3;
    neopixel.fill(r5, g5, b5);
    neopixel.show();

    display.setText(10, 6, CITY + (state === "ok" ? "" : " (cached)"), 0x07FF);
    display.drawLine(8, 22, 312, 22, 0x07FF);

    // Big temperature
    display.setTextSize(3);
    display.setText(14, 32, Math.round(t) + "C", col);
    display.setTextSize(1);
    display.setText(150, 40, info[0], 0xFFFF);
    display.setText(150, 56, "feels " + Math.round(c.apparent_temperature) + "C", 0x7BEF);

    // Details
    display.setText(14, 84, "humidity " + c.relative_humidity_2m + "%", 0x9CF);
    display.setText(160, 84, "wind " + Math.round(c.wind_speed_10m) + " km/h", 0x9CF);

    // 3-day forecast
    display.drawLine(8, 104, 312, 104, 0x39E7);
    var d = data.daily;
    if (d && d.time) {
        for (var i = 0; i < 3 && i < d.time.length; i++) {
            var yy = 112 + i * 26;
            var di = wmo(d.weather_code[i]);
            // date: "12-13" from "2026-12-13"
            var ds = d.time[i].length >= 10 ? d.time[i].substring(5) : d.time[i];
            display.setText(14, yy, ds, 0xFFFF);
            display.setText(70, yy, di[0], di[1]);
            display.setText(230, yy, Math.round(d.temperature_2m_min[i]) + ".." +
                           Math.round(d.temperature_2m_max[i]) + "C", 0xFFE0);
        }
    }

    display.setText(10, 216, "A: refresh   auto 15min   hold B: menu", 0x7BEF);
    display.flush();
}

m5stack.setLoop(loop);
console.log("weather started for", CITY, LAT, LON);
