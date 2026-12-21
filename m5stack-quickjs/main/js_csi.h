/*
 * M5Stack QuickJS OS — Wi-Fi Channel State Information (js_csi)
 *
 * Captures 802.11 LLTF 52-subcarrier CSI vectors from the ESP32 Wi-Fi radio
 * (filtering to the active AP BSSID when connected) plus optional low-rate
 * ICMP gateway keepalive probing so CSI frames stream steadily even on an
 * idle network.
 *
 * JS API:
 *   csi.start(probeHz?)   enable CSI capture (probeHz default 25, 0..50)
 *   csi.stop()            disable CSI capture + stop probe task
 *   csi.active()          -> bool
 *   csi.stats()           -> { active, count, rateHz, rssi, channel, hasTargetMac }
 *   csi.readAmps()        -> Float32Array(52) normalized amplitudes or null
 */

#ifndef JS_CSI_H
#define JS_CSI_H

#include <stdbool.h>
#include <stdint.h>
#include "quickjs.h"

#define JS_CSI_SUBCARRIERS 52

void js_csi_init(JSContext *ctx);

/* C API (exported to native .elf modules) */
bool     js_csi_start_raw(int probe_hz);
void     js_csi_stop_raw(void);
bool     js_csi_is_active_raw(void);
uint32_t js_csi_count_raw(void);
bool     js_csi_pop_amps_raw(float *amps_out, int max_sub,
                             int *out_n, int *out_rssi, uint32_t *out_seq);

#endif /* JS_CSI_H */
