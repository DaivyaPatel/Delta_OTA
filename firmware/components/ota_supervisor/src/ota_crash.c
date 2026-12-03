#include <string.h>
#include "esp_attr.h"
#include "esp_core_dump.h"
#include "esp_system.h"
#include "ota_crash.h"

#define RTC_CRASH_MAGIC 0x43525348U /* "CRSH" */

typedef struct {
    uint32_t magic;
    uint32_t reset_reason;
    uint8_t  failed_slot;
} rtc_crash_crumb_t;

RTC_NOINIT_ATTR static rtc_crash_crumb_t s_rtc_crumb;
static ota_crash_report_t s_cached_report;
static bool s_has_cached_report = false;

void ota_crash_init(const ota_journal_t *journal)
{
    if (journal == NULL) {
        return;
    }
    if (journal->current.state == OTA_STATE_PENDING_VERIFY) {
        s_rtc_crumb.magic = RTC_CRASH_MAGIC;
        s_rtc_crumb.reset_reason = (uint32_t)esp_reset_reason();
        s_rtc_crumb.failed_slot = journal->current.target_slot;
        s_has_cached_report = false;
    } else if (journal->current.state == OTA_STATE_ROLLBACK ||
               esp_core_dump_image_check() == ESP_OK) {
        if (s_rtc_crumb.magic != RTC_CRASH_MAGIC) {
            s_rtc_crumb.magic = RTC_CRASH_MAGIC;
            s_rtc_crumb.reset_reason = (uint32_t)esp_reset_reason();
            s_rtc_crumb.failed_slot = (journal->current.active_slot ^ 1U);
        }
        /* Extract coredump summary BEFORE UART0 enters binary OTA mode */
        s_has_cached_report = false;
        ota_crash_extract(journal, &s_cached_report);
        s_has_cached_report = true;
    }
}

bool ota_crash_is_pending(const ota_journal_t *journal)
{
    if (journal == NULL) {
        return false;
    }
    if (journal->current.state == OTA_STATE_ROLLBACK) {
        return true;
    }
    return s_has_cached_report;
}

esp_err_t ota_crash_extract(const ota_journal_t *journal, ota_crash_report_t *out)
{
    if (journal == NULL || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_has_cached_report) {
        *out = s_cached_report;
        return ESP_OK;
    }

    memset(out, 0, sizeof(*out));
    out->reset_reason = (s_rtc_crumb.magic == RTC_CRASH_MAGIC)
                            ? s_rtc_crumb.reset_reason
                            : (uint32_t)esp_reset_reason();
    out->failed_slot = (s_rtc_crumb.magic == RTC_CRASH_MAGIC)
                           ? s_rtc_crumb.failed_slot
                           : (uint8_t)(journal->current.active_slot ^ 1U);
    out->rollback_count = journal->current.rollback_count;

    if (esp_core_dump_image_check() == ESP_OK) {
        esp_core_dump_summary_t summary;
        if (esp_core_dump_get_summary(&summary) == ESP_OK) {
            out->has_coredump = 1U;
            out->exc_pc = summary.exc_pc;
            memcpy(out->exc_task, summary.exc_task, sizeof(out->exc_task));
#if CONFIG_IDF_TARGET_ARCH_XTENSA
            out->exc_cause = summary.ex_info.exc_cause;
            out->exc_vaddr = summary.ex_info.exc_vaddr;
            memcpy(out->regs, summary.ex_info.exc_a, sizeof(out->regs));
#endif
            uint32_t depth = summary.exc_bt_info.depth;
            if (depth > 16U) {
                depth = 16U;
            }
            out->bt_depth = (uint8_t)depth;
            for (uint32_t i = 0U; i < depth; i++) {
                out->bt_pcs[i] = (uint32_t)summary.exc_bt_info.bt[i];
            }
        }
    }

    return ESP_OK;
}

esp_err_t ota_crash_clear(ota_journal_t *journal)
{
    if (journal == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_core_dump_image_erase();
    s_rtc_crumb.magic = 0U;
    s_has_cached_report = false;

    if (journal->current.state == OTA_STATE_ROLLBACK) {
        ota_journal_record_t next = journal->current;
        next.state = OTA_STATE_IDLE;
        next.boot_attempts = 0U;
        if (ota_journal_commit(journal, &next) != 0) {
            return ESP_FAIL;
        }
    }

    return ESP_OK;
}
