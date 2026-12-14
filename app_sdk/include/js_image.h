#pragma once

#include "quickjs.h"

/* display.drawImage(src, x?, y?, maxW?, maxH?, fit?)
 * src: file path string ("/sd/...", "pic.jpg" -> /storage/pic.jpg),
 *      ArrayBuffer, or TypedArray (JPEG/PNG/BMP/GIF). */
JSValue js_display_draw_image(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv);
