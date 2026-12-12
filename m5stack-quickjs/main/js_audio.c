/*
 * M5Stack QuickJS OS — Audio: speaker + microphone (see js_audio.h)
 *
 * Speaker: ESP-IDF v5.3 new DAC continuous driver (esp_driver_dac) on
 * DAC_CHANNEL_1 (GPIO25). A generator task fills the DMA buffer with 8-bit
 * samples (sine for tones). Mic: esp_adc oneshot driver, ADC1 (GPIO34 is
 * ADC1_CH6 — ADC1 is the unit safe to use while Wi-Fi runs).
 */

#include <math.h>
#include <string.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_adc/adc_oneshot.h"
#include "driver/dac_continuous.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "js_audio.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

static const char *TAG = "js-audio";

#define AUD_DAC_GPIO      25      /* DAC1 -> speaker amp (Fire) */
#define AUD_MIC_GPIO      34      /* ADC1_CH6 (Fire mic) */
#define AUD_RATE_DEF      22050
#define AUD_BUF_SAMPLES   512     /* 8-bit samples per DMA buffer chunk */
#define AUD_DESC_NUM      3

/* --- speaker state --- */
static dac_continuous_handle_t s_dac = NULL;
static TaskHandle_t s_tone_task = NULL;
static volatile bool s_tone_active = false;
static volatile float s_tone_freq = 440.0f;
static volatile int s_tone_amp = 120;
static volatile int64_t s_tone_end_us = 0;    /* 0 = forever */
static uint32_t s_rate = AUD_RATE_DEF;

/* --- mic state --- */
static adc_oneshot_unit_handle_t s_adc = NULL;
static adc_channel_t s_mic_chan = ADC_CHANNEL_6;

/* ------------------------------------------------------------------ */
/* Speaker                                                             */
/* ------------------------------------------------------------------ */

static bool audio_dac_init(uint32_t rate)
{
    if (s_dac) return true;

    dac_continuous_config_t cfg = {
        .chan_mask = DAC_CHANNEL_MASK_CH0,   /* GPIO25 = Fire speaker */
        .desc_num = AUD_DESC_NUM,
        .buf_size = AUD_BUF_SAMPLES,
        .freq_hz = rate,
        .offset = 0,
        .clk_src = DAC_DIGI_CLK_SRC_DEFAULT,
        .chan_mode = DAC_CHANNEL_MODE_SIMUL,
    };
    if (dac_continuous_new_channels(&cfg, &s_dac) != ESP_OK) {
        s_dac = NULL;
        return false;
    }
    if (dac_continuous_enable(s_dac) != ESP_OK) {
        dac_continuous_del_channels(s_dac);
        s_dac = NULL;
        return false;
    }
    s_rate = rate;
    ESP_LOGI(TAG, "DAC speaker ready: GPIO%d @ %u Hz", AUD_DAC_GPIO, (unsigned)rate);
    return true;
}

static void tone_task(void *arg)
{
    uint8_t *buf = heap_caps_malloc(AUD_BUF_SAMPLES, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    if (!buf) {
        ESP_LOGE(TAG, "tone task: OOM");
        s_tone_active = false;
        s_tone_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    float phase = 0.0f;
    const float two_pi = 2.0f * (float)M_PI;

    while (s_tone_active) {
        /* Duration check (0 = forever). */
        if (s_tone_end_us && esp_timer_get_time() > s_tone_end_us) {
            s_tone_active = false;
            break;
        }

        float freq = s_tone_freq;
        int amp = s_tone_amp;
        float dphase = two_pi * freq / (float)s_rate;
        for (int i = 0; i < AUD_BUF_SAMPLES; i++) {
            phase += dphase;
            if (phase >= two_pi) phase -= two_pi;
            buf[i] = (uint8_t)(128 + (int)(amp * sinf(phase)));
        }

        size_t loaded = 0;
        if (dac_continuous_write(s_dac, buf, AUD_BUF_SAMPLES, &loaded, 200) != ESP_OK) {
            ESP_LOGW(TAG, "tone: DAC write stalled");
            break;
        }
    }

    /* Final silence so the speaker doesn't click mid-wave. */
    memset(buf, 128, AUD_BUF_SAMPLES);
    size_t loaded = 0;
    dac_continuous_write(s_dac, buf, AUD_BUF_SAMPLES, &loaded, 200);

    heap_caps_free(buf);
    s_tone_task = NULL;
    vTaskDelete(NULL);
}

static JSValue js_audio_setup(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    uint32_t rate = AUD_RATE_DEF;
    if (argc >= 1) {
        int r;
        if (JS_ToInt32(ctx, &r, argv[0]) || r < 1000 || r > 44100)
            return JS_ThrowTypeError(ctx, "audio.setup(rateHz 1000..44100)");
        rate = (uint32_t)r;
    }
    return audio_dac_init(rate) ? JS_TRUE : JS_FALSE;
}

static JSValue js_audio_tone(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int freq;
    if (argc < 1 || JS_ToInt32(ctx, &freq, argv[0]) || freq < 1 || freq > 8000)
        return JS_ThrowTypeError(ctx, "audio.tone(freqHz, ms?)");
    if (!audio_dac_init(s_rate))
        return JS_ThrowTypeError(ctx, "audio: DAC init failed");

    int ms = 0;
    if (argc >= 2) JS_ToInt32(ctx, &ms, argv[1]);

    if (s_tone_active) {
        /* Restart: update params of the running task. */
        s_tone_freq = (float)freq;
        s_tone_end_us = ms > 0 ? (int64_t)esp_timer_get_time() + (int64_t)ms * 1000 : 0;
        return JS_TRUE;
    }

    s_tone_freq = (float)freq;
    s_tone_end_us = ms > 0 ? (int64_t)esp_timer_get_time() + (int64_t)ms * 1000 : 0;
    s_tone_active = true;
    if (xTaskCreate(tone_task, "js-tone", 4096, NULL, 4, &s_tone_task) != pdPASS) {
        s_tone_active = false;
        return JS_ThrowTypeError(ctx, "audio: tone task OOM");
    }
    return JS_TRUE;
}

static JSValue js_audio_stop(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    s_tone_active = false;
    return JS_TRUE;
}

static JSValue js_audio_playing(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewBool(ctx, s_tone_active);
}

static JSValue js_audio_volume(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int v;
    if (argc < 1 || JS_ToInt32(ctx, &v, argv[0]))
        return JS_ThrowTypeError(ctx, "audio.volume(0..255)");
    s_tone_amp = v < 0 ? 0 : (v > 255 ? 255 : v);
    return JS_UNDEFINED;
}

/* ------------------------------------------------------------------ */
/* Microphone                                                          */
/* ------------------------------------------------------------------ */

static bool audio_mic_init(void)
{
    if (s_adc) return true;

    adc_oneshot_unit_init_cfg_t ucfg = { .unit_id = ADC_UNIT_1 };
    if (adc_oneshot_new_unit(&ucfg, &s_adc) != ESP_OK) {
        s_adc = NULL;
        return false;
    }
    adc_oneshot_chan_cfg_t ccfg = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    if (adc_oneshot_config_channel(s_adc, s_mic_chan, &ccfg) != ESP_OK) {
        return false;
    }
    ESP_LOGI(TAG, "mic ready: GPIO%d (ADC1_CH%d)", AUD_MIC_GPIO, (int)s_mic_chan);
    return true;
}

static JSValue js_audio_mic_read(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!audio_mic_init())
        return JS_ThrowTypeError(ctx, "audio: mic init failed");
    int raw = 0;
    if (adc_oneshot_read(s_adc, s_mic_chan, &raw) != ESP_OK)
        return JS_ThrowTypeError(ctx, "mic read failed");
    return JS_NewInt32(ctx, raw);
}

static JSValue js_audio_mic_level(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!audio_mic_init())
        return JS_ThrowTypeError(ctx, "audio: mic init failed");
    int64_t sum = 0;
    const int n = 16;
    for (int i = 0; i < n; i++) {
        int raw = 0;
        if (adc_oneshot_read(s_adc, s_mic_chan, &raw) == ESP_OK) sum += raw;
    }
    return JS_NewInt32(ctx, (int)(sum / n));
}

void js_audio_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("setup",    1, js_audio_setup),
        JS_CFUNC_DEF("tone",     2, js_audio_tone),
        JS_CFUNC_DEF("stop",     0, js_audio_stop),
        JS_CFUNC_DEF("playing",  0, js_audio_playing),
        JS_CFUNC_DEF("volume",   1, js_audio_volume),
        JS_CFUNC_DEF("micRead",  0, js_audio_mic_read),
        JS_CFUNC_DEF("micLevel", 0, js_audio_mic_level),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "audio", obj);
}
