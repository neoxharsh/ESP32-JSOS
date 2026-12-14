/*
 * M5Stack QuickJS OS — microSD card (js_sd)
 *
 * The Fire's SD slot shares SCK/MOSI (GPIO18/23) with the LCD; only CS(4)
 * and MISO(19) are exclusive to it. Both peripherals can't own the bus at
 * once, so SD access uses BUS HANDOVER:
 *
 *   sd.mount()   -> release the LCD SPI bus, init the SD bus, mount /sd.
 *                   The LCD keeps showing the last frame (no refresh while
 *                   mounted — display.flush() is a no-op, see js_display).
 *   sd.unmount() -> unmount, free the SD bus, restore the LCD bus.
 *
 * JS API:
 *   sd.mount() / sd.unmount() / sd.mounted()
 *   sd.info()      -> {totalMB, freeMB}|null
 *   sd.list(dir?)  -> [{name,size,dir}]   (paths relative to /sd)
 *   sd.readText(p) / sd.writeText(p, s) / sd.exists(p) / sd.remove(p) / sd.mkdir(p)
 */
#ifndef JS_SD_H
#define JS_SD_H

#include "quickjs.h"

void js_sd_init_js(JSContext *ctx);

#endif /* JS_SD_H */
