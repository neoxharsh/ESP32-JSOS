/*
 * M5Stack QuickJS OS — Audio: speaker + microphone (see js_audio.h)
 *
 * Speaker: ESP-IDF v5.3 new DAC continuous driver (esp_driver_dac) on
 * DAC_CHANNEL_1 (GPIO25). A generator task fills the DMA buffer with 8-bit
 * samples (sine for tones). Mic: esp_adc oneshot driver, ADC1 (GPIO34 is
 * ADC1_CH6 — ADC1 is the unit safe to use while Wi-Fi runs).
 *
 * Added Dec 12: WAV recorder (mic -> WAV files on storage, 8-bit PCM mono)
 * and WAV player (file -> DAC). The recorder paces itself with an esp_timer
 * deadline and yields ~10 ms per batch, so the JS loop keeps running.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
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

/* --- recorder state --- */
static TaskHandle_t s_rec_task = NULL;
static volatile bool s_rec_active = false;
static volatile bool s_rec_stop = false;
static char s_rec_file[128] = "/storage/record.wav";
static uint32_t s_rec_rate = 11025;
static uint32_t s_rec_max_us = 30u * 1000000u;
static int s_rec_shift = 4;                 /* (raw-2048) >> shift -> 8-bit */
static volatile uint32_t s_rec_samples = 0;
static volatile int s_rec_peak = 0;         /* recent deviation 0..127 (UI meter) */

/* --- WAV player state --- */
static TaskHandle_t s_play_task = NULL;
static volatile bool s_play_active = false;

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
    if (s_play_active) return JS_FALSE;   /* WAV playback owns the DAC */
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

void js_audio_stop_raw(void)
{
    s_tone_active = false;
    s_play_active = false;   /* also stops WAV playback */
}

static JSValue js_audio_stop(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    js_audio_stop_raw();
    return JS_TRUE;
}

static JSValue js_audio_playing(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewBool(ctx, s_tone_active || s_play_active);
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

int js_audio_mic_read_raw(void)
{
    if (s_rec_active || !audio_mic_init()) return -1;
    int raw = 0;
    if (adc_oneshot_read(s_adc, s_mic_chan, &raw) != ESP_OK) return -1;
    return raw;
}

static JSValue js_audio_mic_read(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (s_rec_active) return JS_NewInt32(ctx, -1);   /* recorder owns the ADC */
    int raw = js_audio_mic_read_raw();
    if (raw < 0) return JS_ThrowTypeError(ctx, "mic read failed");
    return JS_NewInt32(ctx, raw);
}

static JSValue js_audio_mic_level(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (s_rec_active) return JS_NewInt32(ctx, -1);   /* recorder owns the ADC */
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

/* ------------------------------------------------------------------ */
/* WAV recorder (mic -> 8-bit PCM mono file)                           */
/* ------------------------------------------------------------------ */

static void wav_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* Standard 44-byte canonical WAV header (PCM mono, `bits`-bit). */
static void wav_write_hdr(FILE *f, uint32_t rate, int bits, uint32_t data_bytes)
{
    uint8_t h[44];
    memset(h, 0, sizeof(h));
    int align = bits / 8;
    memcpy(h, "RIFF", 4);      wav_put_u32(h + 4, 36 + data_bytes);
    memcpy(h + 8, "WAVE", 4);
    memcpy(h + 12, "fmt ", 4); wav_put_u32(h + 16, 16);
    h[20] = 1; h[21] = 0;                       /* PCM */
    h[22] = 1; h[23] = 0;                       /* mono */
    wav_put_u32(h + 24, rate);
    wav_put_u32(h + 28, rate * align);          /* byte rate */
    h[32] = (uint8_t)align; h[33] = 0;          /* block align */
    h[34] = (uint8_t)bits; h[35] = 0;
    memcpy(h + 36, "data", 4); wav_put_u32(h + 40, data_bytes);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, 44, f);
}

static void rec_task(void *arg)
{
    FILE *f = fopen(s_rec_file, "wb");
    if (!f) {
        ESP_LOGE(TAG, "rec: cannot open %s", s_rec_file);
        s_rec_active = false;
        s_rec_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    wav_write_hdr(f, s_rec_rate, 8, 0);   /* placeholder; patched at the end */

    /* Calibrate the ADC burst speed so the 10 ms-yield pacing lands on the
     * requested sample rate: cycle = delay(10 ms) + N*ups  =>  N = rate*0.01
     * / (1 - rate*ups/1e6). */
    int tmp = 0;
    int64_t t0 = esp_timer_get_time();
    for (int i = 0; i < 32; i++) adc_oneshot_read(s_adc, s_mic_chan, &tmp);
    float ups = (float)(esp_timer_get_time() - t0) / 32.0f;   /* µs per sample */
    float denom = 1.0f - s_rec_rate * ups / 1e6f;
    int nbatch = (denom > 0.15f) ? (int)(s_rec_rate * 0.01f / denom) : 256;
    if (nbatch < 16) nbatch = 16;
    if (nbatch > 256) nbatch = 256;
    ESP_LOGI(TAG, "rec: %u Hz, batch %d (~%.0f µs/sample), file %s",
             (unsigned)s_rec_rate, nbatch, ups, s_rec_file);

    uint8_t batch[256];
    s_rec_samples = 0;
    int64_t start = esp_timer_get_time();
    while (!s_rec_stop) {
        int64_t elapsed = esp_timer_get_time() - start;
        if (elapsed > (int64_t)s_rec_max_us) break;

        int peak = 0;
        for (int i = 0; i < nbatch; i++) {
            int raw = 0;
            if (adc_oneshot_read(s_adc, s_mic_chan, &raw) != ESP_OK) raw = 2048;
            int v = 128 + ((raw - 2048) >> s_rec_shift);
            if (v < 0) v = 0;
            if (v > 255) v = 255;
            batch[i] = (uint8_t)v;
            int dev = v > 128 ? v - 128 : 128 - v;
            if (dev > peak) peak = dev;
        }
        s_rec_peak = peak;
        fwrite(batch, 1, (size_t)nbatch, f);
        s_rec_samples += (uint32_t)nbatch;

        /* Pace from the sample count (self-correcting): sleep most of the
         * remaining batch time in 10 ms yields, spin out the last few ms. */
        int64_t deadline = start + (int64_t)s_rec_samples * 1000000 / (int64_t)s_rec_rate;
        int64_t now;
        while ((now = esp_timer_get_time()) < deadline) {
            if (deadline - now > 12000) vTaskDelay(1);
        }
    }

    wav_write_hdr(f, s_rec_rate, 8, s_rec_samples);
    fclose(f);
    s_rec_active = false;
    s_rec_task = NULL;
    ESP_LOGI(TAG, "rec done: %u samples (%.1f s) -> %s",
             (unsigned)s_rec_samples, (double)s_rec_samples / s_rec_rate, s_rec_file);
    vTaskDelete(NULL);
}

/* audio.recordStart(file?, rateHz?, maxSeconds?, shift?) -> bool */
static JSValue js_audio_record_start(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (s_rec_active) return JS_TRUE;
    if (s_play_active)
        return JS_ThrowTypeError(ctx, "audio: WAV playback active — stop it first");
    if (!audio_mic_init())
        return JS_ThrowTypeError(ctx, "audio: mic init failed");

    /* filename: absolute path or relative to /storage */
    snprintf(s_rec_file, sizeof(s_rec_file), "/storage/record.wav");
    if (argc >= 1 && !JS_IsUndefined(argv[0]) && !JS_IsNull(argv[0])) {
        const char *fn = JS_ToCString(ctx, argv[0]);
        if (fn) {
            if (fn[0] == '/') snprintf(s_rec_file, sizeof(s_rec_file), "%s", fn);
            else              snprintf(s_rec_file, sizeof(s_rec_file), "/storage/%s", fn);
            JS_FreeCString(ctx, fn);
        }
    }
    if (argc >= 2) {
        int r;
        if (!JS_ToInt32(ctx, &r, argv[1]) && r >= 8000 && r <= 22050) s_rec_rate = (uint32_t)r;
        else return JS_ThrowTypeError(ctx, "audio: rate must be 8000..22050");
    } else s_rec_rate = 11025;
    if (argc >= 3) {
        int s;
        if (!JS_ToInt32(ctx, &s, argv[2]) && s >= 1 && s <= 120) s_rec_max_us = (uint32_t)s * 1000000u;
    } else s_rec_max_us = 30u * 1000000u;
    if (argc >= 4) {
        int sh;
        if (!JS_ToInt32(ctx, &sh, argv[3]) && sh >= 0 && sh <= 8) s_rec_shift = sh;
    } else s_rec_shift = 4;

    s_rec_stop = false;
    if (xTaskCreate(rec_task, "js-rec", 4096, NULL, 4, &s_rec_task) != pdPASS) {
        s_rec_task = NULL;
        return JS_ThrowTypeError(ctx, "audio: recorder task OOM");
    }
    s_rec_active = true;
    return JS_TRUE;
}

/* audio.recordStop() -> bool */
static JSValue js_audio_record_stop(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    s_rec_stop = true;
    return JS_TRUE;
}

/* audio.recording() -> bool */
static JSValue js_audio_recording(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewBool(ctx, s_rec_active);
}

/* audio.recordLevel() -> 0..100 (peak deviation; -1 when not recording) */
static JSValue js_audio_record_level(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (!s_rec_active) return JS_NewInt32(ctx, -1);
    int p = s_rec_peak;
    return JS_NewInt32(ctx, p * 100 / 128);
}

/* audio.recordInfo() -> {recording, file, samples, seconds, rate} */
static JSValue js_audio_record_info(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "recording", JS_NewBool(ctx, s_rec_active));
    JS_SetPropertyStr(ctx, o, "file", JS_NewString(ctx, s_rec_file));
    JS_SetPropertyStr(ctx, o, "samples", JS_NewInt32(ctx, (int32_t)s_rec_samples));
    JS_SetPropertyStr(ctx, o, "seconds", JS_NewFloat64(ctx, (double)s_rec_samples / s_rec_rate));
    JS_SetPropertyStr(ctx, o, "rate", JS_NewInt32(ctx, (int)s_rec_rate));
    return o;
}

/* ------------------------------------------------------------------ */
/* WAV player (8/16-bit PCM mono -> DAC)                               */
/* ------------------------------------------------------------------ */

typedef struct {
    FILE *f;
    uint32_t rate;
    int bits;
    uint32_t data_len;   /* 0 = until EOF */
} wav_play_args_t;

/* Walk the RIFF chunks; fill rate/bits/data range. PCM mono only. */
static bool wav_parse(FILE *f, uint32_t *rate, int *bits,
                      uint32_t *data_off, uint32_t *data_len)
{
    uint8_t h[12];
    if (fread(h, 1, 12, f) != 12) return false;
    if (memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return false;
    uint8_t ch[8];
    while (fread(ch, 1, 8, f) == 8) {
        uint32_t csz = (uint32_t)ch[4] | ((uint32_t)ch[5] << 8) |
                       ((uint32_t)ch[6] << 16) | ((uint32_t)ch[7] << 24);
        if (!memcmp(ch, "fmt ", 4)) {
            uint8_t fmt[16];
            if (fread(fmt, 1, 16, f) != 16) return false;
            uint16_t format = (uint16_t)(fmt[0] | (fmt[1] << 8));
            uint16_t chan   = (uint16_t)(fmt[2] | (fmt[3] << 8));
            *rate = (uint32_t)fmt[4] | ((uint32_t)fmt[5] << 8) |
                    ((uint32_t)fmt[6] << 16) | ((uint32_t)fmt[7] << 24);
            *bits = (int)(fmt[14] | (fmt[15] << 8));
            if (format != 1 || chan != 1) return false;
        } else if (!memcmp(ch, "data", 4)) {
            *data_off = (uint32_t)ftell(f);
            *data_len = csz;
            return (*rate > 0 && (*bits == 8 || *bits == 16));
        } else {
            long skip = (long)csz + (csz & 1);
            if (fseek(f, skip, SEEK_CUR) != 0) return false;
        }
    }
    return false;
}

static void play_task(void *arg)
{
    wav_play_args_t *a = (wav_play_args_t *)arg;

    /* Stop any tone and wait for its task to release the DAC. */
    s_tone_active = false;
    int waits = 0;
    while (s_tone_task && waits++ < 60) vTaskDelay(pdMS_TO_TICKS(10));

    /* Re-init the DAC at the file's rate if needed. */
    if (s_dac) {
        dac_continuous_del_channels(s_dac);
        s_dac = NULL;
    }
    if (!audio_dac_init(a->rate)) {
        ESP_LOGE(TAG, "wav: DAC init @%u failed", (unsigned)a->rate);
        fclose(a->f); free(a);
        s_play_active = false;
        s_play_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "wav play: %u Hz %d-bit -> %s",
             (unsigned)a->rate, a->bits, s_rec_file);

    uint8_t *buf = heap_caps_malloc(1024, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    if (!buf) {
        ESP_LOGE(TAG, "wav: OOM");
        fclose(a->f); free(a);
        s_play_active = false;
        s_play_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    size_t samples_per = 256;
    size_t in_bytes = samples_per * (size_t)(a->bits / 8);
    uint32_t played = 0;
    while (s_play_active) {
        if (a->data_len && played >= a->data_len) break;
        size_t want = in_bytes;
        if (a->data_len) {
            uint32_t left = a->data_len - played;
            if (left < (uint32_t)want) want = left;
        }
        size_t n = fread(buf, 1, want, a->f);
        if (n == 0) break;
        if (a->bits == 16) {
            /* take the high byte of each LE sample */
            for (size_t i = 0; i + 1 < n; i += 2) buf[i / 2] = buf[i + 1];
            n /= 2;
        }
        played += (uint32_t)n;
        size_t loaded = 0;
        if (dac_continuous_write(s_dac, buf, n, &loaded, 200) != ESP_OK) {
            ESP_LOGW(TAG, "wav: DAC write stalled");
            break;
        }
    }

    /* Tail of silence so the speaker doesn't click. */
    memset(buf, 128, 512);
    size_t loaded = 0;
    dac_continuous_write(s_dac, buf, 512, &loaded, 200);

    fclose(a->f);
    free(buf);
    free(a);
    s_play_active = false;
    s_play_task = NULL;
    ESP_LOGI(TAG, "wav done: %u bytes played", (unsigned)played);
    vTaskDelete(NULL);
}

/* audio.playWav(file) -> bool (throws on bad file) */
static JSValue js_audio_play_wav(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_ThrowTypeError(ctx, "audio.playWav(file)");
    const char *fn = JS_ToCString(ctx, argv[0]);
    if (!fn) return JS_EXCEPTION;
    char path[160];
    if (fn[0] == '/') snprintf(path, sizeof(path), "%s", fn);
    else              snprintf(path, sizeof(path), "/storage/%s", fn);
    JS_FreeCString(ctx, fn);

    FILE *f = fopen(path, "rb");
    if (!f) return JS_ThrowTypeError(ctx, "audio: cannot open %s", path);

    uint32_t rate = 0, data_len = 0, data_off = 0;
    int bits = 0;
    if (!wav_parse(f, &rate, &bits, &data_off, &data_len)) {
        fclose(f);
        return JS_ThrowTypeError(ctx, "audio: not a PCM mono 8/16-bit WAV");
    }
    if (data_off) fseek(f, (long)data_off, SEEK_SET);
    if (s_play_active) return JS_ThrowTypeError(ctx, "audio: already playing");

    wav_play_args_t *a = malloc(sizeof(*a));
    if (!a) { fclose(f); return JS_ThrowTypeError(ctx, "audio: OOM"); }
    a->f = f; a->rate = rate; a->bits = bits; a->data_len = data_len;

    s_play_active = true;
    if (xTaskCreate(play_task, "js-wav", 4096, NULL, 4, &s_play_task) != pdPASS) {
        s_play_active = false;
        fclose(f); free(a);
        return JS_ThrowTypeError(ctx, "audio: player task OOM");
    }
    return JS_TRUE;
}

/* Web UI tone hook (httpd task): freq<=0 stops; same guards as audio.tone(). */
bool js_audio_web_tone(int freq, int ms)
{
    if (freq <= 0) {          /* stop request */
        s_tone_active = false;
        return true;
    }
    if (freq > 8000) return false;
    if (s_play_active) return false;          /* WAV playback owns the DAC */
    if (!audio_dac_init(s_rate)) return false;
    s_tone_freq = (float)freq;
    s_tone_end_us = ms > 0 ? (int64_t)esp_timer_get_time() + (int64_t)ms * 1000 : 0;
    if (s_tone_active) return true;           /* restart the running task */
    s_tone_active = true;
    if (xTaskCreate(tone_task, "js-tone", 4096, NULL, 4, &s_tone_task) != pdPASS) {
        s_tone_active = false;
        return false;
    }
    return true;
}

void js_audio_init(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);

    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("setup",        1, js_audio_setup),
        JS_CFUNC_DEF("tone",         2, js_audio_tone),
        JS_CFUNC_DEF("stop",         0, js_audio_stop),
        JS_CFUNC_DEF("playing",      0, js_audio_playing),
        JS_CFUNC_DEF("volume",       1, js_audio_volume),
        JS_CFUNC_DEF("micRead",      0, js_audio_mic_read),
        JS_CFUNC_DEF("micLevel",     0, js_audio_mic_level),
        JS_CFUNC_DEF("recordStart",  4, js_audio_record_start),
        JS_CFUNC_DEF("recordStop",   0, js_audio_record_stop),
        JS_CFUNC_DEF("recording",    0, js_audio_recording),
        JS_CFUNC_DEF("recordLevel",  0, js_audio_record_level),
        JS_CFUNC_DEF("recordInfo",   0, js_audio_record_info),
        JS_CFUNC_DEF("playWav",      1, js_audio_play_wav),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));

    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "audio", obj);
}
