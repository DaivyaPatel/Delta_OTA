#ifndef OTA_CRASH_H
#define OTA_CRASH_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "ota_journal.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct __attribute__((packed)) {
    uint32_t reset_reason;
    uint32_t exc_pc;
    uint32_t exc_cause;
    uint32_t exc_vaddr;
    uint8_t  failed_slot;
    uint8_t  bt_depth;
    uint8_t  has_coredump;
    uint8_t  reserved;
    uint32_t rollback_count;
    char     exc_task[16];
    uint32_t regs[16];
    uint32_t bt_pcs[16];
} ota_crash_report_t;

_Static_assert(sizeof(ota_crash_report_t) == 168U, "ota_crash_report_t must be 168 bytes");

/**
 * @brief Record RTC_NOINIT breadcrumb when booting in PENDING_VERIFY,
 *        or detect pending crash telemetry after ROLLBACK.
 */
void ota_crash_init(const ota_journal_t *journal);

/**
 * @brief Returns true if a coredump or rollback crash report is available.
 */
bool ota_crash_is_pending(const ota_journal_t *journal);

/**
 * @brief Extract structured crash diagnostics from flash coredump + RTC breadcrumb.
 */
esp_err_t ota_crash_extract(const ota_journal_t *journal, ota_crash_report_t *out);

/**
 * @brief Erase flash coredump, clear RTC breadcrumb, and transition journal ROLLBACK -> IDLE.
 */
esp_err_t ota_crash_clear(ota_journal_t *journal);

#ifdef __cplusplus
}
#endif

#endif /* OTA_CRASH_H */
