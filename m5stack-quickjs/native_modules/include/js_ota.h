/*
 * M5Stack QuickJS OS — OTA firmware updates (js_ota)
 *
 * Partition layout keeps `factory` + `storage` at their proven addresses
 * and adds otadata + ota_0/ota_1 in the free flash space. The web endpoint
 * streams an uploaded .bin straight into the inactive OTA slot, verifies
 * it (esp_ota_end checks the image checksum), marks it bootable and
 * reboots. GET /api/firmware/backup streams the running image back out so
 * a known-good copy can be kept on the PC.
 */
#ifndef JS_OTA_H
#define JS_OTA_H

#include <stdbool.h>
#include <stddef.h>
#include "quickjs.h"

/* Streaming upload (called from the httpd task). */
bool js_ota_begin(size_t total_size);                 /* opens the target slot */
bool js_ota_write(const void *data, size_t len);      /* feed body chunks */
bool js_ota_finish(void);                             /* verify + set boot + (reboot scheduled by caller) */
void js_ota_abort(void);

/* Status for the web UI / JS. */
const char *js_ota_current_partition(void);           /* "factory"/"ota_0"/"ota_1" */
const char *js_ota_next_partition(void);              /* target for the next update */

/* Running-image readback (firmware backup downloads). */
long js_ota_running_size(void);
long js_ota_read_at(uint32_t offset, void *buf, uint32_t len);

#endif /* JS_OTA_H */
