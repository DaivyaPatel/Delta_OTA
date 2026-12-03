#ifndef OTA_JOURNAL_ESP_H
#define OTA_JOURNAL_ESP_H

#include "esp_err.h"
#include "esp_partition.h"
#include "ota_journal.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const esp_partition_t *partition;
} ota_journal_esp_ctx_t;

/**
 * @brief Bind an ota_flash_hal_t to the "ota_journal" flash partition and initialize journal.
 */
esp_err_t ota_journal_esp_open(ota_journal_t *journal,
                               ota_flash_hal_t *hal,
                               ota_journal_esp_ctx_t *ctx);

#ifdef __cplusplus
}
#endif

#endif /* OTA_JOURNAL_ESP_H */
