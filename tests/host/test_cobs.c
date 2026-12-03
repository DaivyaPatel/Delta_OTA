#include <stdint.h>
#include <string.h>
#include "ota_cobs.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void assert_no_internal_zeros(const uint8_t *encoded, size_t enc_len)
{
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(2U, (uint32_t)enc_len);
    TEST_ASSERT_EQUAL_HEX8(0x00U, encoded[enc_len - 1U]);
    for (size_t i = 0U; i < enc_len - 1U; i++) {
        TEST_ASSERT_NOT_EQUAL_HEX8(0x00U, encoded[i]);
    }
}

static void test_cobs_encode_empty(void)
{
    uint8_t out[8];
    size_t n = ota_cobs_encode(NULL, 0U, out, sizeof(out));
    TEST_ASSERT_EQUAL_UINT32(2U, (uint32_t)n);
    TEST_ASSERT_EQUAL_HEX8(0x01U, out[0]);
    TEST_ASSERT_EQUAL_HEX8(0x00U, out[1]);
}

static void test_cobs_encode_single_zero(void)
{
    const uint8_t in[1] = {0x00U};
    uint8_t out[8];
    size_t n = ota_cobs_encode(in, sizeof(in), out, sizeof(out));
    TEST_ASSERT_EQUAL_UINT32(3U, (uint32_t)n);
    TEST_ASSERT_EQUAL_HEX8(0x01U, out[0]);
    TEST_ASSERT_EQUAL_HEX8(0x01U, out[1]);
    TEST_ASSERT_EQUAL_HEX8(0x00U, out[2]);
}

static void test_cobs_encode_254_nonzero(void)
{
    uint8_t in[254];
    uint8_t out[OTA_COBS_MAX_ENCODED_SIZE(254)];
    memset(in, 0xA5, sizeof(in));

    size_t n = ota_cobs_encode(in, sizeof(in), out, sizeof(out));
    TEST_ASSERT_EQUAL_UINT32(257U, (uint32_t)n);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, out[0]);
    TEST_ASSERT_EQUAL_HEX8(0x01U, out[255]);
    assert_no_internal_zeros(out, n);
}

static void test_cobs_encode_255_nonzero(void)
{
    uint8_t in[255];
    uint8_t out[OTA_COBS_MAX_ENCODED_SIZE(255)];
    memset(in, 0x5A, sizeof(in));

    size_t n = ota_cobs_encode(in, sizeof(in), out, sizeof(out));
    TEST_ASSERT_EQUAL_UINT32(258U, (uint32_t)n);
    TEST_ASSERT_EQUAL_HEX8(0xFFU, out[0]);
    TEST_ASSERT_EQUAL_HEX8(0x02U, out[255]);
    TEST_ASSERT_EQUAL_HEX8(0x5AU, out[256]);
    assert_no_internal_zeros(out, n);
}

static void test_cobs_encode_512_zeros(void)
{
    uint8_t in[512];
    uint8_t out[OTA_COBS_MAX_ENCODED_SIZE(512)];
    memset(in, 0x00, sizeof(in));

    size_t n = ota_cobs_encode(in, sizeof(in), out, sizeof(out));
    TEST_ASSERT_EQUAL_UINT32(514U, (uint32_t)n);
    assert_no_internal_zeros(out, n);
}

static void test_cobs_encode_buffer_too_small(void)
{
    const uint8_t in[4] = {1U, 2U, 3U, 4U};
    uint8_t out[4];
    TEST_ASSERT_EQUAL_UINT32(0U, (uint32_t)ota_cobs_encode(in, sizeof(in), out, sizeof(out)));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cobs_encode_empty);
    RUN_TEST(test_cobs_encode_single_zero);
    RUN_TEST(test_cobs_encode_254_nonzero);
    RUN_TEST(test_cobs_encode_255_nonzero);
    RUN_TEST(test_cobs_encode_512_zeros);
    RUN_TEST(test_cobs_encode_buffer_too_small);
    return UNITY_END();
}
