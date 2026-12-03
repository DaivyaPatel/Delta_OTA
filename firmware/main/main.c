#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "ota_crash.h"
#include "ota_engine.h"
#include "ota_journal_esp.h"
#include "ota_protocol.h"
#include "ota_supervisor.h"
#include "poison_faults.h"
#include "uart_transport.h"

#ifndef FW_VERSION_STR
#define FW_VERSION_STR CONFIG_DELTA_OTA_FW_VERSION
#endif

static const char *TAG = "delta_ota";

static const esp_partition_t *verify_partition(esp_partition_type_t type,
                                               esp_partition_subtype_t subtype,
                                               const char *label,
                                               uint32_t expected_size)
{
    const esp_partition_t *part = esp_partition_find_first(type, subtype, label);
    assert(part != NULL);
    assert(part->size == expected_size);
    ESP_LOGI(TAG, "Partition %-11s: offset=0x%06" PRIx32 ", size=%" PRIu32 " bytes [OK]",
             part->label, part->address, part->size);
    return part;
}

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

    verify_partition(ESP_PARTITION_TYPE_DATA, 0x40, "ota_journal", 8192);
    verify_partition(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, "app_a", 0x180000);
    verify_partition(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, "app_b", 0x180000);
    verify_partition(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, "coredump", 0x10000);

    static ota_journal_t journal;
    static ota_flash_hal_t journal_hal;
    static ota_journal_esp_ctx_t journal_ctx;
    ESP_ERROR_CHECK(ota_journal_esp_open(&journal, &journal_hal, &journal_ctx));
    ESP_LOGI(TAG, "Journal: seq=%" PRIu32 ", state=%u, active_slot=%u, target_slot=%u",
             journal.current.seq_num,
             journal.current.state,
             journal.current.active_slot,
             journal.current.target_slot);

    ota_crash_init(&journal);
    ESP_ERROR_CHECK(ota_supervisor_start(&journal));
    poison_faults_check_and_trigger();

    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "Entering OTA UART protocol mode (921600 baud)...");

    static ota_transport_t uart_transport;
    static ota_uart_ctx_t uart_ctx;
    ESP_ERROR_CHECK(ota_uart_transport_init(&uart_transport, &uart_ctx,
                                            UART_NUM_0, 921600,
                                            UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE,
                                            true));

    static ota_engine_cfg_t engine_cfg = {
        .transport = &uart_transport,
        .journal = &journal,
        .fw_version = FW_VERSION_STR,
        .crash_report_pending = false,
    };

    for (;;) {
        ota_engine_poll(&engine_cfg, 1000U);
    }
}
