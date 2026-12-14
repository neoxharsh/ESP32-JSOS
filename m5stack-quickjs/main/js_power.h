/*
 * M5Stack QuickJS OS — Power / battery (js_power)
 *
 * The Fire's battery is managed by the IP5306 power IC on the internal I2C
 * bus at 0x75 (custom I2C version). There is no battery-voltage ADC on the
 * Fire — the IP5306 reports a coarse 5-step level (this matches M5Stack's
 * own Power library and the official "Fire cannot read battery voltage"
 * note):
 *
 *   reg 0x70 bit3  charging (charge enabled/active)
 *   reg 0x71 bit3  charge complete
 *   reg 0x78 [7:4] level index: 0x0=100% 0x8=75% 0xC=50% 0xE=25% other=0%
 *
 *   power.status()      -> {level, charging, full, raw0, raw1, raw2, raw3}
 *   power.level()       -> 0..100, or -1 if the IP5306 didn't answer
 *   power.isCharging()  -> bool
 *   power.isFull()      -> bool
 */

#ifndef JS_POWER_H
#define JS_POWER_H

#include <stdbool.h>
#include "quickjs.h"

void js_power_init(JSContext *ctx);
int js_power_battery_level(void);
bool js_power_charging(void);

#endif /* JS_POWER_H */