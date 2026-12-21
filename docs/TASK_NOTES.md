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
  image (~33 s, needs the new 60 s cap) -> wsrv.nl JPEG (10,962 bytes) ->
  displayed on screen; app re-uploaded with IMAGE_API_TIMEOUT_MS=55000.
- Toolchain note: ~/.espressif/python_env/idf5.3_py3.13_env/bin/python3 symlink
  was re-pointed to /usr/bin/python3.13 (system python moved to 3.15).
  Build: IDF_PYTHON_ENV_PATH=~/.espressif/python_env/idf5.3_py3.13_env idf.py -B build build

## Open
- Firmware source changes (js_net.c, js_watchdog.c) uncommitted in git.
- Image Studio contains a hardcoded Gemini API key — do NOT commit as-is.
- IMPORTANT: launch apps remotely with `m5osRunApp("...")` (shell wrapper),
  NOT `m5stack.runApp` — the latter bypasses the menu's runningApp flag, so
  the app's setLoop callback is registered but never invoked.