#include <inttypes.h>
#include "esp_heap_caps.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ota_crc32.h"
#include "ota_supervisor.h"

static const char *TAG = "ota_supervisor";
static uint8_t s_check_buf[4096];

static bool verify_flash_integrity(const ota_journal_record_t *rec)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running == NULL || rec->target_image_size == 0U || rec->target_image_size > running->size) {
        ESP_LOGE(TAG, "Self-test 1 FAIL: invalid running partition or target_image_size");
        return false;
    }

    uint32_t crc = 0U;
    uint32_t off = 0U;
    while (off < rec->target_image_size) {
        size_t chunk = rec->target_image_size - off;
        if (chunk > sizeof(s_check_buf)) {
            chunk = sizeof(s_check_buf);
        }
        if (esp_partition_read(running, off, s_check_buf, chunk) != ESP_OK) {
            ESP_LOGE(TAG, "Self-test 1 FAIL: flash read error at 0x%" PRIx32, off);
            return false;
        }
        crc = ota_crc32_update(crc, s_check_buf, chunk);
        off += (uint32_t)chunk;
    }

    if (crc != rec->target_image_crc32) {
        ESP_LOGE(TAG, "Self-test 1 FAIL: CRC mismatch (got=0x%08" PRIx32 ", exp=0x%08" PRIx32 ")",
                 crc, rec->target_image_crc32);
        return false;
    }

    esp_image_metadata_t meta;
    esp_partition_pos_t pos = { .offset = running->address, .size = running->size };
    if (esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &pos, &meta) != ESP_OK) {
        ESP_LOGE(TAG, "Self-test 1 FAIL: esp_image_verify failed");
        return false;
    }

    ESP_LOGI(TAG, "Self-test 1 PASS: flash CRC32 + image signature valid");
    return true;
}

static bool verify_peripherals_and_heap(void)
{
    int64_t t0 = esp_timer_get_time();
    vTaskDelay(pdMS_TO_TICKS(10));
    int64_t t1 = esp_timer_get_time();
    if (t1 <= t0) {
        ESP_LOGE(TAG, "Self-test 2 FAIL: system timer not advancing");
        return false;
    }

    uint32_t free_heap = esp_get_free_heap_size();
    uint32_t largest_blk = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    if (free_heap < (uint32_t)CONFIG_OTA_MIN_FREE_HEAP ||
        largest_blk < (uint32_t)CONFIG_OTA_MIN_LARGEST_BLOCK) {
        ESP_LOGE(TAG, "Self-test 3 FAIL: heap=%" PRIu32 " (<%d) largest=%" PRIu32 " (<%d)",
                 free_heap, CONFIG_OTA_MIN_FREE_HEAP,
                 largest_blk, CONFIG_OTA_MIN_LARGEST_BLOCK);
        return false;
    }

    return true;
}

static void supervisor_task(void *arg)
{
    ota_journal_t *journal = (ota_journal_t *)arg;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));

    ESP_LOGW(TAG, "PENDING_VERIFY active (attempt %u/3): starting %d ms health window",
             journal->current.boot_attempts,
             CONFIG_OTA_VERIFY_WINDOW_MS);

    if (!verify_flash_integrity(&journal->current) || !verify_peripherals_and_heap()) {
        ESP_LOGE(TAG, "Initial self-tests failed! Restarting to trigger rollback count.");
        esp_task_wdt_delete(NULL);
        vTaskDelay(pdMS_TO_TICKS(100));
        esp_restart();
    }

    const int64_t start_us = esp_timer_get_time();
    const int64_t window_us = (int64_t)CONFIG_OTA_VERIFY_WINDOW_MS * 1000LL;

    while ((esp_timer_get_time() - start_us) < window_us) {
        esp_task_wdt_reset();
        uint32_t free_heap = esp_get_free_heap_size();
        uint32_t largest_blk = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
        if (free_heap < (uint32_t)CONFIG_OTA_MIN_FREE_HEAP ||
            largest_blk < (uint32_t)CONFIG_OTA_MIN_LARGEST_BLOCK) {
            ESP_LOGE(TAG, "Heap check failed during stability window (free=%" PRIu32 ", largest=%" PRIu32 ")",
                     free_heap, largest_blk);
            esp_task_wdt_delete(NULL);
            vTaskDelay(pdMS_TO_TICKS(100));
            esp_restart();
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    ota_journal_record_t next = journal->current;
    next.state = OTA_STATE_VALID;
    next.active_slot = journal->current.target_slot;
    next.boot_attempts = 0U;
    if (ota_journal_commit(journal, &next) == 0) {
        ESP_LOGI(TAG, "Health verification PASSED! Promoted slot %u to VALID (seq=%" PRIu32 ")",
                 next.active_slot, journal->current.seq_num);
    } else {
        ESP_LOGE(TAG, "Failed to commit VALID state to journal!");
    }

    esp_task_wdt_delete(NULL);
    vTaskDelete(NULL);
}

esp_err_t ota_supervisor_start(ota_journal_t *journal)
{
    if (journal == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (journal->current.state != OTA_STATE_PENDING_VERIFY) {
        return ESP_OK;
    }

    BaseType_t ok = xTaskCreate(supervisor_task, "ota_supervisor", 4096, journal, 5, NULL);
    return (ok == pdPASS) ? ESP_OK : ESP_ERR_NO_MEM;
}
