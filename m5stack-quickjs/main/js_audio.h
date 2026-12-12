/*
 * M5Stack QuickJS OS — Audio: speaker + microphone (js_audio)
 *
 * Fire hardware: 1W speaker driven by the ESP32's internal 8-bit DAC on
 * GPIO25 (DAC1), and an analog microphone on GPIO34 (ADC1_CH6).
 *
 *   audio.setup(rateHz?)        init speaker (default 22050 Hz); auto-called
 *   audio.tone(freqHz, ms?)     play a tone (non-blocking; ms=0 -> until stop)
 *   audio.stop()                stop playback
 *   audio.playing()             -> bool
 *   audio.volume(0..255)        amplitude (default 120)
 *   audio.micRead()             -> one ADC sample 0..4095 (auto-inits mic)
 *   audio.micLevel()            -> averaged level 0..4095 over 16 samples
 */

#ifndef JS_AUDIO_H
#define JS_AUDIO_H

#include "quickjs.h"

void js_audio_init(JSContext *ctx);

#endif /* JS_AUDIO_H */
