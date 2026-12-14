#pragma once

#include <stdbool.h>
#include "quickjs.h"

/* Initialize hardware (ILI9341 via SPI on M5Stack Fire) */
void js_display_hw_init(void);

/* Turn on the LCD backlight */
void js_display_backlight_on(void);

/* Register display module with QuickJS context */
void js_display_init(JSContext *ctx);

/* Flush the internal frame buffer (or a sub-rectangle) to the screen.
 * Call this once per frame from JS loop(). */
void js_display_hw_flush(void);
void js_display_hw_flush_rect(int x, int y, int w, int h);

/* SPI bus handover (microSD support — js_sd.c). While the SD card owns
 * the bus, flush() is a no-op and the panel holds its last frame. */
void js_display_bus_release(void);
void js_display_bus_reinit(void);
bool js_display_bus_is_active(void);

/* Get framebuffer pointer and dimensions (set by hw_init) */
uint16_t *js_display_framebuffer(void);
int  js_display_width(void);
int  js_display_height(void);

/* Check if a color value is valid (16-bit RGB565 or 32-bit ARGB8888) */
static inline int is_valid_color(uint32_t c) {
    /* We accept both RGB565 (0-65535) and full 32-bit colors */
    return 1;
}
