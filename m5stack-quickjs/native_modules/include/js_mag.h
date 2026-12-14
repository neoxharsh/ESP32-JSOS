/*
 * M5Stack QuickJS OS — 3-axis magnetometer (js_mag)
 *
 * Driver for the Fire's onboard BMM150 (I2C 0x10).
 *
 *   mag.setup(addr?)   init sensor (default 0x10)
 *   mag.read()         -> {x, y, z} raw 13/13/15-bit counts (compass apps:
 *                        heading = atan2(y, x); calibrate offsets in JS)
 *   mag.whoami()       -> chip ID register (0x32 = BMM150)
 */

#ifndef JS_MAG_H
#define JS_MAG_H

#include <stdbool.h>
#include <stdint.h>
#include "quickjs.h"

void js_mag_init(JSContext *ctx);
bool js_mag_read_raw(int16_t *x, int16_t *y, int16_t *z);

#endif /* JS_MAG_H */
