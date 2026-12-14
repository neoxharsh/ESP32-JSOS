/*
 * M5Stack QuickJS OS — NeoPixel / WS2812 / SK6812 strips (js_neopixel)
 *
 * RMT-driven addressable RGB LEDs. The M5Stack Fire has an onboard LED bar
 * on GPIO15 (M5GO base "SIG" pin); external strips work on any GPIO.
 *
 *   neopixel.setup(gpio, num, brightness?)  -> true on success
 *   neopixel.setPixel(i, r, g, b)
 *   neopixel.fill(r, g, b)
 *   neopixel.clear()
 *   neopixel.show()          push the buffer to the strip(s)
 *   neopixel.brightness(v)   0..255 master brightness (affects set/fill)
 *   neopixel.colorOrder(s?)  get or set wire byte order (default "GRB")
 *   neopixel.progress(pct, r?, g?, b?, bgR?, bgG?, bgB?)
 *                            show 0..100% progress bar (lazy-inits Fire bar)
 *
 * Timing: WS2812B/SK6812 at 100 ns RMT resolution — T0H=300ns/T0L=900ns,
 * T1H=900ns/T1L=300ns, GRB byte order by default, MSB first.
 */

#ifndef JS_NEOPIXEL_H
#define JS_NEOPIXEL_H

#include "quickjs.h"
#include <stdbool.h>

void js_neopixel_init(JSContext *ctx);

/* Web UI control (called from the httpd task — mutex-protected, safe).
 * js_np_web_set lazy-inits the Fire bar (GPIO15 x10) if no app has.
 * Last writer wins: an animating app overwrites web colors on its next
 * frame — by design. */
bool js_np_web_set(int r, int g, int b);
bool js_np_web_off(void);
bool js_np_set_pixel_raw(int idx, int r, int g, int b);
bool js_np_fill_raw(int r, int g, int b);
bool js_np_show_raw(void);

#endif /* JS_NEOPIXEL_H */
