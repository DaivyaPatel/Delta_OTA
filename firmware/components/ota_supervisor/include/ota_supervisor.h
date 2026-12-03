#ifndef OTA_SUPERVISOR_H
#define OTA_SUPERVISOR_H

#include "esp_err.h"
#include "ota_journal.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Start the staged health-verification supervisor if journal is PENDING_VERIFY.
 */
esp_err_t ota_supervisor_start(ota_journal_t *journal);

#ifdef __cplusplus
}
#endif

#endif /* OTA_SUPERVISOR_H */
