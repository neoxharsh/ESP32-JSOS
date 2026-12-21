# TASK NOTES — ESP32-JSOS (M5Stack Fire)

## Goal
Make `media/image_studio.js` generate + display AI images without breaking
`runApp` (Web IDE eval) or tripping the freeze watchdog.

## Done
- image_studio.js rewritten as non-blocking state machine (ST_PROMPT → ST_IMAGE
  → ST_DOWNLOAD); one blocking net call per setLoop frame; uploaded to
  /storage/apps/media/image_studio.js (local: /tmp/image_studio_fixed.js).
- Firmware caps raised (main/js_net.c, main/js_watchdog.c), built with IDF 5.3
  and OTA'd to device (ota_1):
  - BODY_CAP 16 KB -> 256 KB; text buffers now growable (start 16 KB, double).
  - net.get(url, timeoutMs?, maxBytes?) and net.post(url, body, ct?, timeoutMs?, maxBytes?)
  - TIMEOUT_MAX 20 s -> 60 s; WD_TIMEOUT_MS 45 s -> 120 s.
- Verified live: watchdog armed 120000 ms; net.get/post arity 3,5; 20.3 KB body
  fetched OK (> old 16 KB cap); image_studio launches in <1 s.
- Full pipeline verified end-to-end on new firmware: Gemini prompt -> GrexLabs
  image (~33-44 s, needs the new 60 s cap) -> wsrv.nl JPEG -> displayed.
- App hardened (12,389 B, uploaded): 3 attempts/cycle, 10 s retry delay,
  attempt 3 falls back to Pollinations (free, direct JPEG, no key; URL format
  verified 200 OK/1.5 s). Firmware caps committed (4c00a17).
- Menu bug fixed: apps/main.js had undeclared `dirty = true` (ReferenceError
  on A-hold back-nav); removed, uploaded to device, reboot verified.
- Toolchain: idf5.3 venv python3 symlink -> /usr/bin/python3.13.
  Build: IDF_PYTHON_ENV_PATH=~/.espressif/python_env/idf5.3_py3.13_env idf.py -B build build
- Image Studio overlay UI (17,805 B, uploaded + verified live): top ticker bar
  (NEXT/RETRY/GEN mm:ss, right-aligned mint on slate 0x1084 + 1px mint accent)
  and bottom marquee bar scrolling the prompt right-to-left (~22 px/s,
  loop-rate-independent stepping via elapsed/45ms windows), both updated with
  partial flushRect; bars also overlay the displayed image. Fixed latent bug:
  string colors ("#FFFFFF") coerced to black by JS_ToInt32 — all now RGB565
  ints. Verified via /api/screen RLE decode: countdown "NEXT 03:43" correct +
  ticking; marquee shifting ~20-25 px/s; full gen cycle still works.

- Background-fetch update (18,758 B, uploaded + verified live): once the first
  image is on the panel, subsequent cycles never clear it — generate()/fail()/
  stepPrompt/stepImage/stepDownload skip drawScreen() when imageShown=true, so
  the old image persists through prompt fetch, image gen, and retries (only the
  ticker/marquee bars overlay it). Marquee sped up 45->30 ms (~33 px/s). Verified
  via /api/screen: image region 0 px diff during gen (incl. a Gemini-error retry
  window), new image replaced old after completion (64,550 px diff), marquee
  resumed. LIMITATION: ticker/marquee freeze during blocking net.* calls (JS
  thread blocked); a native .elf async-fetch/scroll task is NOT viable — flush
  uses one global SPI handle + DMA buffer with no mutex, xTaskCreate not in the
  elf export list, and network time is the real bottleneck anyway.
- /api/eval takes the RAW JS body (not JSON); app module vars are module-scoped
  (invisible to REPL eval) — verify via /api/screen RLE captures instead.

- Background preload + instant swap (21,439 B, uploaded + verified live):
  showImage() now immediately kicks off the NEXT prompt->image->download cycle
  while the current image stays on the panel; on completion the image is parked
  (`pendingReady`) instead of displayed, and at the 300 s deadline it swaps in
  instantly (drawImage of the already-downloaded file) and the following preload
  starts. Retry logic unchanged (ticker still shows RETRY countdown; a failed
  preload just keeps the current image). Marquee now scrolls `displayedPrompt`
  (not the pipeline's `currentPrompt`) so the on-panel prompt stays stable.
  Button A swaps a pending image instantly, else generates. Verified full cycle
  live: first gen (with Gemini retry) displayed t=769 s, preload ready t=807 s,
  deadline t=1069 s -> "Automatic swap triggered" + image on panel in 0.4 s,
  next preload ran (Gemini errors -> retries -> Pollinations fallback -> ready).
  NOTE: Pollinations fallback served a 338 B file that passed the >100 B
  validity check — may render blank; consider raising the minimum size.

- Async net API + colorful prompts (firmware OTA'd to ota_0, app 25,441 B uploaded):
  - main/js_net.c: http_req refactored into JS-free `net_perform` +
    `net_result_to_js`; added net.getAsync/postAsync/downloadAsync (4 in-flight
    slots, one 10 KB worker task `net_async`, results drained by
    `js_net_poll()` from app_loop() beside js_timer_poll/js_service_poll). Worker
    never touches a JSValue; callbacks run on the main/QuickJS task.
  - image_studio.js: uses *Async when present (HAS_ASYNC), blocking per-frame
    fallback for old firmware; callbacks chain prompt->image->download;
    `appActive()` (lastLoopAt) drops callbacks that fire after backToMenu.
    Gemini prompt rewritten: vivid photorealistic, bold palette, golden-hour
    lighting, crisp detail, 4:3, no text/watermarks, max 35 words.
  - Verified live: net.*Async typeof function; async GET cb ok:true 243 ms;
    full cycle Gemini 4 s -> GrexLabs ~44 s -> wsrv 26.8 KB -> displayed;
    RLE captures during the 44 s wait showed ticker + marquee still updating.

## Open
- Image Studio app (with hardcoded Gemini key) lives only on device + /tmp —
  never commit it as-is; externalize the key before adding to repo.
- Pollinations fallback path not yet exercised on-device (GrexLabs succeeded
  first try in verification runs); watch logs for "Pollinations fallback".
- IMPORTANT: launch apps remotely with `m5osRunApp("...")` (shell wrapper),
  NOT `m5stack.runApp` — the latter bypasses the menu's runningApp flag, so
  the app's setLoop callback is registered but never invoked.