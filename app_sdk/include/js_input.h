#pragma once

#include "quickjs.h"

/* Initialize hardware (M5Stack Fire buttons on GPIO 39, 38, 37) */
void js_input_hw_init(void);

/* Register input module with QuickJS context */
void js_input_init(JSContext *ctx);

/* Get current button state: 1 = pressed, 0 = released */
int js_button_state(int key_id);

/* Edge detection — call each frame, returns true if just pressed */
int js_button_was_pressed(int key_id);

/* Edge detection — call each frame, returns true if just released */
int js_button_was_released(int key_id);
