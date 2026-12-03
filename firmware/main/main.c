#include <inttypes.h>
#include <stdio.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"

#ifndef FW_VERSION_STR
#define FW_VERSION_STR CONFIG_DELTA_OTA_FW_VERSION
#endif

static const char *TAG = "delta_ota";

void app_main(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const char *part_label = (running != NULL) ? running->label : "unknown";
    uint32_t part_addr = (running != NULL) ? running->address : 0;

    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "Delta OTA Firmware v%s", FW_VERSION_STR);
    ESP_LOGI(TAG, "Running partition: %s (0x%08" PRIx32 ")", part_label, part_addr);
    ESP_LOGI(TAG, "Free heap: %" PRIu32 " bytes (min: %" PRIu32 " bytes)",
             esp_get_free_heap_size(),
             esp_get_minimum_free_heap_size());
    ESP_LOGI(TAG, "Reset reason: %d", (int)esp_reset_reason());
    ESP_LOGI(TAG, "========================================");
}
