#include "ota_journal_esp.h"

static int esp_flash_read_cb(void *vctx, uint32_t offset, void *buf, size_t len)
{
    ota_journal_esp_ctx_t *ctx = (ota_journal_esp_ctx_t *)vctx;
    return (esp_partition_read(ctx->partition, offset, buf, len) == ESP_OK) ? 0 : -1;
}

static int esp_flash_write_cb(void *vctx, uint32_t offset, const void *data, size_t len)
{
    ota_journal_esp_ctx_t *ctx = (ota_journal_esp_ctx_t *)vctx;
    return (esp_partition_write(ctx->partition, offset, data, len) == ESP_OK) ? 0 : -1;
}

static int esp_flash_erase_cb(void *vctx, uint32_t sector_idx)
{
    ota_journal_esp_ctx_t *ctx = (ota_journal_esp_ctx_t *)vctx;
    uint32_t offset = sector_idx * OTA_JOURNAL_SECTOR_SIZE;
    return (esp_partition_erase_range(ctx->partition, offset, OTA_JOURNAL_SECTOR_SIZE) == ESP_OK) ? 0 : -1;
}

esp_err_t ota_journal_esp_open(ota_journal_t *journal,
                               ota_flash_hal_t *hal,
                               ota_journal_esp_ctx_t *ctx)
{
    if (journal == NULL || hal == NULL || ctx == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    ctx->partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "ota_journal");
    if (ctx->partition == NULL ||
        ctx->partition->size < (OTA_JOURNAL_SECTOR_COUNT * OTA_JOURNAL_SECTOR_SIZE)) {
        return ESP_ERR_NOT_FOUND;
    }

    hal->read = esp_flash_read_cb;
    hal->write = esp_flash_write_cb;
    hal->erase_sector = esp_flash_erase_cb;
    hal->ctx = ctx;

    return (ota_journal_init(journal, hal) == 0) ? ESP_OK : ESP_FAIL;
}
