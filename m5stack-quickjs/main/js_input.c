/*
 * M5Stack QuickJS OS — Input Bindings
 *
 * Monitors M5Stack Fire buttons (KEY_A, KEY_B, KEY_C) and exposes
 * them to JavaScript for game/app input handling.
 */

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "driver/gpio.h"

#include "quickjs.h"

#include "js_input.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "input";

/* M5Stack Fire button GPIOs — active LOW (pull-up, pressed = 0) */
#define BTN_A_PIN  GPIO_NUM_39
#define BTN_B_PIN  GPIO_NUM_38
#define BTN_C_PIN  GPIO_NUM_37

typedef enum {
    KEY_A = 0,
    KEY_B = 1,
    KEY_C = 2,
    KEY_COUNT = 3,
} key_id_t;

static const int btn_pins[KEY_COUNT] = { BTN_A_PIN, BTN_B_PIN, BTN_C_PIN };

/* State tracking for edge detection */
typedef struct {
    int current;       /* current raw state (1=pressed, 0=released) */
    int last;          /* previous frame state */
    int just_pressed;  /* true this frame if transitioned to pressed */
    int just_released; /* true this frame if transitioned to released */
} button_state_t;

static button_state_t g_buttons[KEY_COUNT];

/* Initialize button hardware */
void js_input_hw_init(void) {
    ESP_LOGI(TAG, "Initializing input buttons...");

    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << BTN_A_PIN) | (1ULL << BTN_B_PIN) | (1ULL << BTN_C_PIN),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,  /* buttons pull to GND when pressed */
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io_conf));

    /* Initialize state */
    for (int i = 0; i < KEY_COUNT; i++) {
        g_buttons[i].current = gpio_get_level(btn_pins[i]) ? 0 : 1;
        g_buttons[i].last    = g_buttons[i].current;
        g_buttons[i].just_pressed   = 0;
        g_buttons[i].just_released = 0;
    }

    ESP_LOGI(TAG, "Buttons: A=%d, B=%d, C=%d", BTN_A_PIN, BTN_B_PIN, BTN_C_PIN);
}

int js_button_state(int key_id) {
    if (key_id < 0 || key_id >= KEY_COUNT) return 0;
    /* Read current hardware state */
    g_buttons[key_id].current = gpio_get_level(btn_pins[key_id]) ? 0 : 1;
    return g_buttons[key_id].current;
}

int js_button_was_pressed(int key_id) {
    if (key_id < 0 || key_id >= KEY_COUNT) return 0;
    js_button_state(key_id);   /* MUST refresh from GPIO first — was using stale state */
    button_state_t *b = &g_buttons[key_id];
    b->just_pressed   = (!b->last && b->current);
    b->last           = b->current;
    return b->just_pressed;
}

int js_button_was_released(int key_id) {
    if (key_id < 0 || key_id >= KEY_COUNT) return 0;
    js_button_state(key_id);   /* MUST refresh from GPIO first — was using stale state */
    button_state_t *b = &g_buttons[key_id];
    b->just_released  = (b->last && !b->current);
    b->last           = b->current;
    return b->just_released;
}

/* ---- JS binding functions ---- */

/* buttons.isPressed(key) — key is 0, 1, or 2 for A, B, C */
static JSValue js_buttons_is_pressed(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
    int key;
    if (JS_ToInt32(ctx, &key, argv[0])) return JS_EXCEPTION;
    int state = js_button_state(key);
    return JS_NewBool(ctx, state);
}

/* buttons.wasPressed(key) */
static JSValue js_buttons_was_pressed(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
    int key;
    if (JS_ToInt32(ctx, &key, argv[0])) return JS_EXCEPTION;
    int pressed = js_button_was_pressed(key);
    return JS_NewBool(ctx, pressed);
}

/* buttons.wasReleased(key) */
static JSValue js_buttons_was_released(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv) {
    int key;
    if (JS_ToInt32(ctx, &key, argv[0])) return JS_EXCEPTION;
    int released = js_button_was_released(key);
    return JS_NewBool(ctx, released);
}

/* buttons.readAll() — returns array [a, b, c] */
static JSValue js_buttons_read_all(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
    JSValue arr = JS_NewArray(ctx);
    for (int i = 0; i < KEY_COUNT; i++) {
        js_button_state(i); /* refresh */
        JS_SetPropertyUint32(ctx, arr, i, JS_NewBool(ctx, g_buttons[i].current));
    }
    return arr;
}

/* Register the 'buttons' module with QuickJS */
void js_input_init(JSContext *ctx) {
    ESP_LOGI(TAG, "Registering input JS bindings...");

    JSValue buttons = JS_NewObject(ctx);

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("isPressed",      1, js_buttons_is_pressed),
        JS_CFUNC_DEF("wasPressed",     1, js_buttons_was_pressed),
        JS_CFUNC_DEF("wasReleased",    1, js_buttons_was_released),
        JS_CFUNC_DEF("readAll",        0, js_buttons_read_all),
    };

    JS_SetPropertyFunctionList(ctx, buttons, funcs, countof(funcs));

    /* Also expose key constants */
    JSValue keys = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, keys, "KEY_A", JS_NewInt32(ctx, 0));
    JS_SetPropertyStr(ctx, keys, "KEY_B", JS_NewInt32(ctx, 1));
    JS_SetPropertyStr(ctx, keys, "KEY_C", JS_NewInt32(ctx, 2));
    JS_SetPropertyStr(ctx, buttons, "keys", keys);

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "buttons", buttons);
}
