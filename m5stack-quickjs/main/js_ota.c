/*
 * M5Stack QuickJS OS — OTA firmware updates (see js_ota.h)
 */

#include <string.h>
#include <unistd.h>
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"

#include "js_ota.h"

static const char *TAG = "js-ota";

static const esp_partition_t *s_target = NULL;
static esp_ota_handle_t s_ota = 0;
static bool s_open = false;

const char *js_ota_current_partition(void)
{
    const esp_partition_t *p = esp_ota_get_running_partition();
    return p ? p->label : "?";
}

const char *js_ota_next_partition(void)
{
    /* Explicit target: the OTA slot we are NOT running from. Running from
     * factory (or anything else) -> ota_0 first, then ping-pong. */
    const esp_partition_t *run = esp_ota_get_running_partition();
    const esp_partition_t *o0 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    const esp_partition_t *o1 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, NULL);
    const esp_partition_t *t = NULL;
    if (run && o0 && run->address == o0->address) t = o1 ? o1 : o0;
    else                                          t = o0 ? o0 : o1;
    return t ? t->label : "?";
}

static const esp_partition_t *ota_target_partition(void)
{
    const char *label = js_ota_next_partition();
    const esp_partition_t *o0 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    const esp_partition_t *o1 = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, NULL);
    if (!strcmp(label, "ota_0") && o0) return o0;
    if (!strcmp(label, "ota_1") && o1) return o1;
    return NULL;
}

bool js_ota_begin(size_t total_size)
{
    if (s_open) js_ota_abort();
    s_target = ota_target_partition();
    if (!s_target) {
        ESP_LOGE(TAG, "no OTA partition found");
        return false;
    }
    if (total_size == 0 || total_size > s_target->size) {
        ESP_LOGE(TAG, "bad image size %u (slot %u)", (unsigned)total_size, (unsigned)s_target->size);
        return false;
    }
    esp_err_t err = esp_ota_begin(s_target, total_size, &s_ota);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ota_begin: %s", esp_err_to_name(err));
        return false;
    }
    s_open = true;
    ESP_LOGI(TAG, "OTA start -> %s (%u bytes)", s_target->label, (unsigned)total_size);
    return true;
}

bool js_ota_write(const void *data, size_t len)
{
    if (!s_open) return false;
    esp_err_t err = esp_ota_write(s_ota, data, len);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ota_write: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

bool js_ota_finish(void)
{
    if (!s_open) return false;
    esp_err_t err = esp_ota_end(s_ota);       /* validates the image */
    s_open = false;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ota_end (verify) failed: %s", esp_err_to_name(err));
        return false;
    }
    err = esp_ota_set_boot_partition(s_target);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set_boot_partition failed: %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "OTA OK — next boot: %s", s_target->label);
    return true;
}

void js_ota_abort(void)
{
    if (s_open) {
        esp_ota_abort(s_ota);
        s_open = false;
        ESP_LOGW(TAG, "OTA aborted");
    }
}

long js_ota_running_size(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    return run ? (long)run->size : -1;
}

long js_ota_read_at(uint32_t offset, void *buf, uint32_t len)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (!run || offset >= run->size) return -1;
    if ((uint64_t)offset + len > (uint64_t)run->size) len = run->size - offset;
    if (esp_partition_read(run, offset, buf, len) != ESP_OK) return -1;
    return (long)len;
}
