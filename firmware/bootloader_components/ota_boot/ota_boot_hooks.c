#include <stdint.h>
#include <string.h>
#include "bootloader_flash_priv.h"
#include "esp_flash_partitions.h"
#include "esp_log.h"
#include "esp_rom_crc.h"

/* Must match firmware/components/ota_journal/include/ota_journal.h */
#define OTA_JOURNAL_OFFSET        0x13000U
#define OTA_JOURNAL_SECTOR_SIZE   4096U
#define OTA_JOURNAL_SECTOR_COUNT  2U
#define OTA_JOURNAL_SLOTS_PER_SEC 64U
#define OTA_JOURNAL_MAGIC         0x4F54414AU
#define OTA_JOURNAL_VERSION       0x0001U

#define OTADATA_OFFSET            0x11000U

enum {
    OTA_STATE_IDLE           = 0,
    OTA_STATE_DOWNLOADING    = 1,
    OTA_STATE_PENDING_VERIFY = 2,
    OTA_STATE_VALID          = 3,
    OTA_STATE_ROLLBACK       = 4,
};

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint32_t seq_num;
    uint8_t  state;
    uint8_t  active_slot;
    uint8_t  target_slot;
    uint8_t  boot_attempts;
    uint32_t target_image_size;
    uint32_t target_image_crc32;
    uint32_t committed_target_offset;
    uint32_t committed_patch_offset;
    uint32_t running_crc32;
    uint32_t patch_crc32;
    uint32_t rollback_count;
    uint32_t last_reset_reason;
    uint8_t  reserved[12];
    uint32_t record_crc32;
} boot_journal_rec_t;

_Static_assert(sizeof(boot_journal_rec_t) == 64U, "boot_journal_rec_t must be 64 bytes");

static const char *TAG = "ota_boot";

/* Required by ESP-IDF bootloader hook linker mechanism */
void bootloader_hooks_include(void)
{
}

static uint32_t boot_crc32(const void *data, size_t len)
{
    /* esp_rom_crc32_le(0, buf, len) computes standard IEEE 802.3 CRC32 */
    return esp_rom_crc32_le(0U, (const uint8_t *)data, (uint32_t)len);
}

static int is_valid_rec(const boot_journal_rec_t *rec)
{
    if (rec->magic != OTA_JOURNAL_MAGIC || rec->version != OTA_JOURNAL_VERSION) {
        return 0;
    }
    if (rec->active_slot > 1U || rec->target_slot > 1U) {
        return 0;
    }
    uint32_t calc = boot_crc32(rec, sizeof(boot_journal_rec_t) - sizeof(uint32_t));
    return (calc == rec->record_crc32) ? 1 : 0;
}

static int is_erased(const uint8_t *buf, size_t len)
{
    for (size_t i = 0U; i < len; i++) {
        if (buf[i] != 0xFFU) {
            return 0;
        }
    }
    return 1;
}

static int commit_journal_rec(uint8_t active_sec, uint8_t next_slot, const boot_journal_rec_t *next)
{
    boot_journal_rec_t rec = *next;
    rec.magic = OTA_JOURNAL_MAGIC;
    rec.version = OTA_JOURNAL_VERSION;
    memset(rec.reserved, 0, sizeof(rec.reserved));
    rec.record_crc32 = boot_crc32(&rec, sizeof(rec) - sizeof(uint32_t));

    if (next_slot < OTA_JOURNAL_SLOTS_PER_SEC) {
        uint32_t off = OTA_JOURNAL_OFFSET +
                       (uint32_t)active_sec * OTA_JOURNAL_SECTOR_SIZE +
                       (uint32_t)next_slot * sizeof(rec);
        return (bootloader_flash_write(off, &rec, sizeof(rec), false) == ESP_OK) ? 0 : -1;
    }

    uint8_t alt_sec = (uint8_t)(active_sec ^ 1U);
    uint32_t alt_off = OTA_JOURNAL_OFFSET + (uint32_t)alt_sec * OTA_JOURNAL_SECTOR_SIZE;
    if (bootloader_flash_erase_range(alt_off, OTA_JOURNAL_SECTOR_SIZE) != ESP_OK) {
        return -1;
    }
    if (bootloader_flash_write(alt_off, &rec, sizeof(rec), false) != ESP_OK) {
        return -1;
    }
    uint32_t old_off = OTA_JOURNAL_OFFSET + (uint32_t)active_sec * OTA_JOURNAL_SECTOR_SIZE;
    if (bootloader_flash_erase_range(old_off, OTA_JOURNAL_SECTOR_SIZE) != ESP_OK) {
        return -1;
    }
    return 0;
}

static void select_otadata_slot(uint8_t slot)
{
    esp_ota_select_entry_t s0, s1;
    if (bootloader_flash_read(OTADATA_OFFSET, &s0, sizeof(s0), true) != ESP_OK ||
        bootloader_flash_read(OTADATA_OFFSET + OTA_JOURNAL_SECTOR_SIZE, &s1, sizeof(s1), true) != ESP_OK) {
        return;
    }

    uint32_t max_seq = 0U;
    if (s0.ota_seq != UINT32_MAX &&
        s0.crc == esp_rom_crc32_le(UINT32_MAX, (const uint8_t *)&s0.ota_seq, 4U)) {
        max_seq = s0.ota_seq;
    }
    if (s1.ota_seq != UINT32_MAX &&
        s1.crc == esp_rom_crc32_le(UINT32_MAX, (const uint8_t *)&s1.ota_seq, 4U) &&
        s1.ota_seq > max_seq) {
        max_seq = s1.ota_seq;
    }

    uint32_t new_seq = max_seq + 1U;
    /* ESP-IDF maps (ota_seq - 1) % 2 == 0 -> ota_0, 1 -> ota_1 */
    if (((new_seq - 1U) & 1U) != (uint32_t)slot) {
        new_seq++;
    }

    esp_ota_select_entry_t entry;
    memset(&entry, 0xFF, sizeof(entry));
    entry.ota_seq = new_seq;
    entry.ota_state = ESP_OTA_IMG_VALID;
    entry.crc = esp_rom_crc32_le(UINT32_MAX, (const uint8_t *)&entry.ota_seq, 4U);

    uint32_t target_sec_off = OTADATA_OFFSET + ((s0.ota_seq > s1.ota_seq && s0.ota_seq != UINT32_MAX)
                                                  ? OTA_JOURNAL_SECTOR_SIZE
                                                  : 0U);
    bootloader_flash_erase_range(target_sec_off, OTA_JOURNAL_SECTOR_SIZE);
    bootloader_flash_write(target_sec_off, &entry, sizeof(entry), false);
}

void bootloader_after_init(void)
{
    int found = 0;
    uint32_t best_seq = 0U;
    uint8_t best_sec = 0U;
    uint8_t best_slot = 0U;
    boot_journal_rec_t best_rec;

    for (uint8_t sec = 0U; sec < OTA_JOURNAL_SECTOR_COUNT; sec++) {
        for (uint8_t slot = 0U; slot < OTA_JOURNAL_SLOTS_PER_SEC; slot++) {
            boot_journal_rec_t rec;
            uint32_t off = OTA_JOURNAL_OFFSET +
                           (uint32_t)sec * OTA_JOURNAL_SECTOR_SIZE +
                           (uint32_t)slot * sizeof(rec);
            if (bootloader_flash_read(off, &rec, sizeof(rec), true) != ESP_OK) {
                return;
            }
            if (is_valid_rec(&rec)) {
                if (!found || rec.seq_num > best_seq) {
                    found = 1;
                    best_seq = rec.seq_num;
                    best_sec = sec;
                    best_slot = slot;
                    best_rec = rec;
                }
            }
        }
    }

    if (!found) {
        return;
    }

    uint8_t next_slot = (uint8_t)(best_slot + 1U);
    while (next_slot < OTA_JOURNAL_SLOTS_PER_SEC) {
        boot_journal_rec_t probe;
        uint32_t off = OTA_JOURNAL_OFFSET +
                       (uint32_t)best_sec * OTA_JOURNAL_SECTOR_SIZE +
                       (uint32_t)next_slot * sizeof(probe);
        if (bootloader_flash_read(off, &probe, sizeof(probe), true) != ESP_OK) {
            return;
        }
        if (is_erased((const uint8_t *)&probe, sizeof(probe))) {
            break;
        }
        next_slot++;
    }

    ESP_LOGI(TAG, "Journal seq=%u state=%u active=%u target=%u attempts=%u",
             (unsigned)best_rec.seq_num,
             (unsigned)best_rec.state,
             (unsigned)best_rec.active_slot,
             (unsigned)best_rec.target_slot,
             (unsigned)best_rec.boot_attempts);

    if (best_rec.state == OTA_STATE_PENDING_VERIFY) {
        boot_journal_rec_t next = best_rec;
        next.seq_num = best_rec.seq_num + 1U;
        if (best_rec.boot_attempts >= 3U) {
            ESP_LOGE(TAG, "3-strike boot-loop detected! Rolling back to slot %u",
                     (unsigned)best_rec.active_slot);
            next.state = OTA_STATE_ROLLBACK;
            next.boot_attempts = 0U;
            next.rollback_count = best_rec.rollback_count + 1U;
            next.target_slot = best_rec.active_slot;
            commit_journal_rec(best_sec, next_slot, &next);
            select_otadata_slot(best_rec.active_slot);
        } else {
            next.boot_attempts = (uint8_t)(best_rec.boot_attempts + 1U);
            ESP_LOGW(TAG, "PENDING_VERIFY boot attempt %u/3 on slot %u",
                     (unsigned)next.boot_attempts,
                     (unsigned)best_rec.target_slot);
            commit_journal_rec(best_sec, next_slot, &next);
        }
    }
}
