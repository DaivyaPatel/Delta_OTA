#include <stdint.h>
#include <string.h>
#include "ota_journal.h"
#include "unity.h"

typedef struct {
    uint8_t data[OTA_JOURNAL_SECTOR_COUNT * OTA_JOURNAL_SECTOR_SIZE];
    int     power_cut_active;
    uint32_t cut_after_bytes;
    uint32_t write_calls;
    uint32_t erase_calls;
} nor_flash_emu_t;

static void nor_init(nor_flash_emu_t *emu)
{
    memset(emu->data, 0xFF, sizeof(emu->data));
    emu->power_cut_active = 0;
    emu->cut_after_bytes = 0U;
    emu->write_calls = 0U;
    emu->erase_calls = 0U;
}

static int nor_read(void *ctx, uint32_t offset, void *buf, size_t len)
{
    nor_flash_emu_t *emu = (nor_flash_emu_t *)ctx;
    if (offset + len > sizeof(emu->data)) {
        return -1;
    }
    memcpy(buf, emu->data + offset, len);
    return 0;
}

static int nor_write(void *ctx, uint32_t offset, const void *data, size_t len)
{
    nor_flash_emu_t *emu = (nor_flash_emu_t *)ctx;
    if (offset + len > sizeof(emu->data)) {
        return -1;
    }
    emu->write_calls++;
    const uint8_t *src = (const uint8_t *)data;
    for (size_t i = 0U; i < len; i++) {
        if (emu->power_cut_active && i >= emu->cut_after_bytes) {
            return -1; /* Simulated power loss mid-write! */
        }
        /* NOR flash invariant: cannot turn a 0 bit back into 1 without erase */
        if ((emu->data[offset + i] & src[i]) != src[i]) {
            return -2;
        }
        emu->data[offset + i] &= src[i];
    }
    return 0;
}

static int nor_erase_sector(void *ctx, uint32_t sector_idx)
{
    nor_flash_emu_t *emu = (nor_flash_emu_t *)ctx;
    if (sector_idx >= OTA_JOURNAL_SECTOR_COUNT) {
        return -1;
    }
    emu->erase_calls++;
    memset(emu->data + sector_idx * OTA_JOURNAL_SECTOR_SIZE, 0xFF, OTA_JOURNAL_SECTOR_SIZE);
    return 0;
}

void setUp(void) {}
void tearDown(void) {}

static void test_nor_emulator_enforces_erase_before_rewrite(void)
{
    nor_flash_emu_t emu;
    nor_init(&emu);
    uint8_t zero = 0x00U;
    uint8_t one = 0xFFU;
    TEST_ASSERT_EQUAL_INT(0, nor_write(&emu, 0U, &zero, 1U));
    TEST_ASSERT_EQUAL_INT(-2, nor_write(&emu, 0U, &one, 1U));
    TEST_ASSERT_EQUAL_INT(0, nor_erase_sector(&emu, 0U));
    TEST_ASSERT_EQUAL_INT(0, nor_write(&emu, 0U, &one, 1U));
}

static void test_journal_append_and_rollover_200_commits(void)
{
    nor_flash_emu_t emu;
    nor_init(&emu);
    ota_flash_hal_t hal = {
        .read = nor_read,
        .write = nor_write,
        .erase_sector = nor_erase_sector,
        .ctx = &emu,
    };

    ota_journal_t j;
    TEST_ASSERT_EQUAL_INT(0, ota_journal_init(&j, &hal));
    TEST_ASSERT_EQUAL_UINT32(0U, j.current.seq_num);
    TEST_ASSERT_EQUAL_UINT8(OTA_STATE_IDLE, j.current.state);

    for (uint32_t i = 1U; i <= 200U; i++) {
        ota_journal_record_t next = j.current;
        next.state = OTA_STATE_DOWNLOADING;
        next.target_slot = OTA_SLOT_B;
        next.committed_target_offset = i * 4096U;
        next.committed_patch_offset = i * 512U;
        next.running_crc32 = 0x10000000U + i;
        TEST_ASSERT_EQUAL_INT(0, ota_journal_commit(&j, &next));
    }

    /* Re-scan from cold boot */
    ota_journal_t j2;
    TEST_ASSERT_EQUAL_INT(0, ota_journal_init(&j2, &hal));
    TEST_ASSERT_EQUAL_UINT32(200U, j2.current.seq_num);
    TEST_ASSERT_EQUAL_UINT32(200U * 4096U, j2.current.committed_target_offset);
    TEST_ASSERT_EQUAL_UINT32(200U * 512U, j2.current.committed_patch_offset);
    TEST_ASSERT_EQUAL_UINT32(0x10000000U + 200U, j2.current.running_crc32);
    /* 200 commits with 64 slots/sector = only 3 rollovers -> 6 sector erases total */
    TEST_ASSERT_EQUAL_UINT32(6U, emu.erase_calls);
}

static void test_journal_power_cut_torn_writes_at_every_byte_offset(void)
{
    nor_flash_emu_t emu;
    nor_init(&emu);
    ota_flash_hal_t hal = {
        .read = nor_read,
        .write = nor_write,
        .erase_sector = nor_erase_sector,
        .ctx = &emu,
    };

    ota_journal_t j;
    TEST_ASSERT_EQUAL_INT(0, ota_journal_init(&j, &hal));

    /* Seed 1 valid commit */
    ota_journal_record_t seed = j.current;
    seed.state = OTA_STATE_DOWNLOADING;
    seed.committed_target_offset = 4096U;
    TEST_ASSERT_EQUAL_INT(0, ota_journal_commit(&j, &seed));

    uint32_t expected_seq = 1U;
    for (uint32_t cut = 1U; cut < 64U; cut++) {
        ota_journal_record_t next = j.current;
        next.committed_target_offset += 4096U;

        emu.power_cut_active = 1;
        emu.cut_after_bytes = cut;
        TEST_ASSERT_EQUAL_INT(-1, ota_journal_commit(&j, &next));
        emu.power_cut_active = 0;

        /* Reboot & rescan: must recover exact last valid commit and allow new commits */
        ota_journal_t recovered;
        TEST_ASSERT_EQUAL_INT(0, ota_journal_init(&recovered, &hal));
        TEST_ASSERT_EQUAL_UINT32(expected_seq, recovered.current.seq_num);
        TEST_ASSERT_EQUAL_UINT32(expected_seq * 4096U, recovered.current.committed_target_offset);

        /* Now commit cleanly */
        TEST_ASSERT_EQUAL_INT(0, ota_journal_commit(&recovered, &next));
        expected_seq++;
        j = recovered;
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_nor_emulator_enforces_erase_before_rewrite);
    RUN_TEST(test_journal_append_and_rollover_200_commits);
    RUN_TEST(test_journal_power_cut_torn_writes_at_every_byte_offset);
    return UNITY_END();
}
