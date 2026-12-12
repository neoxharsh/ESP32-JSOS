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
 *
 * Timing: WS2812B/SK6812 at 100 ns RMT resolution — T0H=400ns/T0L=800ns,
 * T1H=800ns/T1L=400ns, GRB byte order, MSB first.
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

#endif /* JS_NEOPIXEL_H */
