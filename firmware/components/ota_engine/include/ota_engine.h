#ifndef OTA_ENGINE_H
#define OTA_ENGINE_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "ota_journal.h"
#include "ota_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const ota_transport_t *transport;
    ota_journal_t         *journal;
    const char            *fw_version;
    bool                   crash_report_pending;
} ota_engine_cfg_t;

/**
 * @brief Run one step (receive & handle one frame) of the OTA protocol loop.
 *
 * Returns ESP_OK on frame handled or timeout, or error on fatal I/O failure.
 */
esp_err_t ota_engine_poll(const ota_engine_cfg_t *cfg, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* OTA_ENGINE_H */
