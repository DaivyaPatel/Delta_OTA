#ifndef OTA_JOURNAL_H
#define OTA_JOURNAL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTA_JOURNAL_MAGIC        0x4F54414AU /* "OTAJ" */
#define OTA_JOURNAL_VERSION      0x0001U
#define OTA_JOURNAL_SECTOR_SIZE  4096U
#define OTA_JOURNAL_SECTOR_COUNT 2U
#define OTA_JOURNAL_SLOTS_PER_SEC (OTA_JOURNAL_SECTOR_SIZE / 64U)

#define OTA_FLAG_COREDUMP_PENDING (1U << 0)

typedef enum {
    OTA_STATE_IDLE           = 0,
    OTA_STATE_DOWNLOADING    = 1,
    OTA_STATE_PENDING_VERIFY = 2,
    OTA_STATE_VALID          = 3,
    OTA_STATE_ROLLBACK       = 4,
} ota_state_t;

typedef enum {
    OTA_SLOT_A = 0,
    OTA_SLOT_B = 1,
} ota_slot_t;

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
} ota_journal_record_t;

_Static_assert(sizeof(ota_journal_record_t) == 64U, "ota_journal_record_t must be 64 bytes");

/**
 * @brief Flash HAL for ota_journal (abstracts esp_partition, bootloader_flash, or host NOR emulator).
 *
 * All callbacks return 0 on success, <0 on error.
 * offset is relative to the start of the 8 KB ota_journal partition [0 .. 8191].
 */
typedef struct {
    int (*read)(void *ctx, uint32_t offset, void *buf, size_t len);
    int (*write)(void *ctx, uint32_t offset, const void *data, size_t len);
    int (*erase_sector)(void *ctx, uint32_t sector_idx);
    void *ctx;
} ota_flash_hal_t;

typedef struct {
    const ota_flash_hal_t *hal;
    ota_journal_record_t   current;
    uint8_t                active_sector; /* 0 or 1 */
    uint8_t                next_slot;     /* 0 .. 64 */
} ota_journal_t;

/**
 * @brief Scan both 4 KB sectors and load the highest-sequence valid record.
 *        If both sectors are empty/corrupt, initializes default IDLE state on SLOT_A.
 */
int ota_journal_init(ota_journal_t *journal, const ota_flash_hal_t *hal);

/**
 * @brief Atomically append a new record (incrementing seq_num) using ping-pong rollover.
 */
int ota_journal_commit(ota_journal_t *journal, const ota_journal_record_t *next_state);

#ifdef __cplusplus
}
#endif

#endif /* OTA_JOURNAL_H */
