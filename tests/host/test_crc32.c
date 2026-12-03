#include <stdint.h>
#include <string.h>
#include "ota_crc32.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_crc32_standard_vector(void)
{
    const uint8_t msg[] = "123456789";
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926U, ota_crc32_calc(msg, 9U));
}

static void test_crc32_empty_and_null(void)
{
    const uint8_t dummy = 0xAAU;
    TEST_ASSERT_EQUAL_HEX32(0x00000000U, ota_crc32_calc(NULL, 0U));
    TEST_ASSERT_EQUAL_HEX32(0x00000000U, ota_crc32_calc(&dummy, 0U));
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926U, ota_crc32_update(0xCBF43926U, &dummy, 0U));
}

static void test_crc32_streaming_equivalence(void)
{
    const uint8_t msg[] = "123456789";
    uint32_t crc = 0U;
    crc = ota_crc32_update(crc, msg, 4U);
    crc = ota_crc32_update(crc, msg + 4, 5U);
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926U, crc);

    /* Byte-by-byte streaming */
    uint32_t byte_crc = 0U;
    for (size_t i = 0; i < 9U; i++) {
        byte_crc = ota_crc32_update(byte_crc, &msg[i], 1U);
    }
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926U, byte_crc);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_crc32_standard_vector);
    RUN_TEST(test_crc32_empty_and_null);
    RUN_TEST(test_crc32_streaming_equivalence);
    return UNITY_END();
}
