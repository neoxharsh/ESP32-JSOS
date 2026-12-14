/*
 * M5Stack QuickJS OS — Audio: speaker + microphone (js_audio)
 *
 * Fire hardware: 1W speaker driven by the ESP32's internal 8-bit DAC on
 * GPIO25 (DAC1), and an analog microphone on GPIO34 (ADC1_CH6).
 *
 *   audio.setup(rateHz?)        init speaker (default 22050 Hz); auto-called
 *   audio.tone(freqHz, ms?)     play a tone (non-blocking; ms=0 -> until stop)
 *   audio.stop()                stop tone AND wav playback
 *   audio.playing()             -> bool (tone or wav)
 *   audio.volume(0..255)        amplitude (default 120)
 *   audio.micRead()             -> one ADC sample 0..4095 (-1 while recording)
 *   audio.micLevel()            -> averaged level 0..4095 over 16 samples
 *
 * WAV recorder/player (8-bit or 16-bit PCM mono):
 *   audio.recordStart(file?, rateHz?, maxSeconds?, shift?)
 *                               record mic to file (default record.wav @
 *                               11025 Hz, 30 s max; shift = gain, lower =
 *                               louder, 0..8, default 4)
 *   audio.recordStop()          finish + finalize the WAV header
 *   audio.recording()           -> bool
 *   audio.recordLevel()         -> 0..100 live peak (-1 when idle)
 *   audio.recordInfo()          -> {recording, file, samples, seconds, rate}
 *   audio.playWav(file)         play a WAV file through the speaker
 *
 * C API (web UI hook, httpd task):
 *   bool js_audio_web_tone(int freqHz, int ms);
 */

#ifndef JS_AUDIO_H
#define JS_AUDIO_H

#include "quickjs.h"
#include <stdbool.h>

void js_audio_init(JSContext *ctx);
bool js_audio_web_tone(int freq, int ms);
void js_audio_stop_raw(void);
int  js_audio_mic_read_raw(void);

#endif /* JS_AUDIO_H */
