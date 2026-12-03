#include <string.h>
#include "ota_journal.h"
#include "ota_crc32.h"

static uint32_t compute_record_crc(const ota_journal_record_t *rec)
{
    return ota_crc32_calc((const uint8_t *)rec, sizeof(ota_journal_record_t) - sizeof(uint32_t));
}

static int is_record_valid(const ota_journal_record_t *rec)
{
    if (rec->magic != OTA_JOURNAL_MAGIC || rec->version != OTA_JOURNAL_VERSION) {
        return 0;
    }
    if (rec->active_slot > OTA_SLOT_B || rec->target_slot > OTA_SLOT_B) {
        return 0;
    }
    return (compute_record_crc(rec) == rec->record_crc32) ? 1 : 0;
}

static int is_slot_erased(const uint8_t *buf, size_t len)
{
    for (size_t i = 0U; i < len; i++) {
        if (buf[i] != 0xFFU) {
            return 0;
        }
    }
    return 1;
}

int ota_journal_init(ota_journal_t *journal, const ota_flash_hal_t *hal)
{
    if (journal == NULL || hal == NULL || hal->read == NULL ||
        hal->write == NULL || hal->erase_sector == NULL) {
        return -1;
    }

    memset(journal, 0, sizeof(*journal));
    journal->hal = hal;

    int found = 0;
    uint32_t best_seq = 0U;
    uint8_t best_sector = 0U;
    uint8_t best_slot = 0U;
    ota_journal_record_t best_rec;

    for (uint8_t sec = 0U; sec < OTA_JOURNAL_SECTOR_COUNT; sec++) {
        for (uint8_t slot = 0U; slot < OTA_JOURNAL_SLOTS_PER_SEC; slot++) {
            ota_journal_record_t rec;
            uint32_t off = (uint32_t)sec * OTA_JOURNAL_SECTOR_SIZE + (uint32_t)slot * sizeof(rec);
            if (hal->read(hal->ctx, off, &rec, sizeof(rec)) != 0) {
                return -1;
            }
            if (is_record_valid(&rec)) {
                if (!found || rec.seq_num > best_seq) {
                    found = 1;
                    best_seq = rec.seq_num;
                    best_sector = sec;
                    best_slot = slot;
                    best_rec = rec;
                }
            }
        }
    }

    if (found) {
        journal->current = best_rec;
        journal->active_sector = best_sector;
        /* Find first truly erased slot at or after best_slot + 1 in active_sector */
        uint8_t next = (uint8_t)(best_slot + 1U);
        while (next < OTA_JOURNAL_SLOTS_PER_SEC) {
            ota_journal_record_t probe;
            uint32_t off = (uint32_t)best_sector * OTA_JOURNAL_SECTOR_SIZE + (uint32_t)next * sizeof(probe);
            if (hal->read(hal->ctx, off, &probe, sizeof(probe)) != 0) {
                return -1;
            }
            if (is_slot_erased((const uint8_t *)&probe, sizeof(probe))) {
                break;
            }
            next++;
        }
        journal->next_slot = next;
    } else {
        journal->current.magic = OTA_JOURNAL_MAGIC;
        journal->current.version = OTA_JOURNAL_VERSION;
        journal->current.seq_num = 0U;
        journal->current.state = OTA_STATE_IDLE;
        journal->current.active_slot = OTA_SLOT_A;
        journal->current.target_slot = OTA_SLOT_A;
        journal->active_sector = 0U;
        journal->next_slot = 0U;
        /* Ensure sector 0 slot 0 is erased if dirty */
        ota_journal_record_t probe;
        if (hal->read(hal->ctx, 0U, &probe, sizeof(probe)) != 0) {
            return -1;
        }
        if (!is_slot_erased((const uint8_t *)&probe, sizeof(probe))) {
            if (hal->erase_sector(hal->ctx, 0U) != 0) {
                return -1;
            }
        }
    }

    return 0;
}

int ota_journal_commit(ota_journal_t *journal, const ota_journal_record_t *next_state)
{
    if (journal == NULL || journal->hal == NULL || next_state == NULL) {
        return -1;
    }

    const ota_flash_hal_t *hal = journal->hal;
    ota_journal_record_t rec = *next_state;
    rec.magic = OTA_JOURNAL_MAGIC;
    rec.version = OTA_JOURNAL_VERSION;
    rec.seq_num = journal->current.seq_num + 1U;
    memset(rec.reserved, 0, sizeof(rec.reserved));
    rec.record_crc32 = compute_record_crc(&rec);

    if (journal->next_slot < OTA_JOURNAL_SLOTS_PER_SEC) {
        uint32_t off = (uint32_t)journal->active_sector * OTA_JOURNAL_SECTOR_SIZE +
                       (uint32_t)journal->next_slot * sizeof(rec);
        if (hal->write(hal->ctx, off, &rec, sizeof(rec)) != 0) {
            return -1;
        }
        ota_journal_record_t verify;
        if (hal->read(hal->ctx, off, &verify, sizeof(verify)) != 0 ||
            memcmp(&rec, &verify, sizeof(rec)) != 0) {
            return -1;
        }
        journal->current = rec;
        journal->next_slot++;
        return 0;
    }

    /* Active sector is full: ping-pong rollover to alternate sector */
    uint8_t alt_sector = (uint8_t)(journal->active_sector ^ 1U);
    if (hal->erase_sector(hal->ctx, alt_sector) != 0) {
        return -1;
    }

    uint32_t alt_off = (uint32_t)alt_sector * OTA_JOURNAL_SECTOR_SIZE;
    if (hal->write(hal->ctx, alt_off, &rec, sizeof(rec)) != 0) {
        return -1;
    }

    ota_journal_record_t verify;
    if (hal->read(hal->ctx, alt_off, &verify, sizeof(verify)) != 0 ||
        memcmp(&rec, &verify, sizeof(rec)) != 0) {
        return -1;
    }

    /* New record is safely persisted in alt_sector; now erase old sector */
    uint8_t old_sector = journal->active_sector;
    if (hal->erase_sector(hal->ctx, old_sector) != 0) {
        return -1;
    }

    journal->current = rec;
    journal->active_sector = alt_sector;
    journal->next_slot = 1U;
    return 0;
}
