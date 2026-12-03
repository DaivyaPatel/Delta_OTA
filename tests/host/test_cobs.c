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

static uint32_t xorshift32(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void test_cobs_roundtrip_10000_random(void)
{
    uint8_t raw[1024];
    uint8_t enc[OTA_COBS_MAX_ENCODED_SIZE(1024)];
    uint8_t dec[1024];
    uint32_t rng = 0x12345678U;

    for (uint32_t iter = 0U; iter < 10000U; iter++) {
        size_t len = (size_t)(xorshift32(&rng) % 1025U);
        for (size_t i = 0U; i < len; i++) {
            uint32_t r = xorshift32(&rng);
            /* Bias 15% toward 0x00 to exercise zero-splitting heavily */
            raw[i] = ((r & 0xFFU) < 38U) ? 0x00U : (uint8_t)(r >> 8);
        }

        size_t enc_len = ota_cobs_encode(raw, len, enc, sizeof(enc));
        TEST_ASSERT_GREATER_OR_EQUAL_UINT32(2U, (uint32_t)enc_len);
        assert_no_internal_zeros(enc, enc_len);

        size_t dec_len = 0U;
        int rc = ota_cobs_decode(enc, enc_len - 1U, dec, sizeof(dec), &dec_len);
        TEST_ASSERT_EQUAL_INT(0, rc);
        TEST_ASSERT_EQUAL_UINT32((uint32_t)len, (uint32_t)dec_len);
        if (len > 0U) {
            TEST_ASSERT_EQUAL_UINT8_ARRAY(raw, dec, len);
        }
    }
}

static void test_cobs_decode_rejects_malformed(void)
{
    uint8_t dec[32];
    size_t out_len = 0U;

    /* Empty input */
    const uint8_t dummy = 0x01U;
    TEST_ASSERT_EQUAL_INT(-1, ota_cobs_decode(&dummy, 0U, dec, sizeof(dec), &out_len));

    /* Unexpected zero inside frame */
    const uint8_t bad_zero[] = {0x03U, 0x11U, 0x00U};
    TEST_ASSERT_EQUAL_INT(-1, ota_cobs_decode(bad_zero, sizeof(bad_zero), dec, sizeof(dec), &out_len));

    /* Code byte points past end of frame */
    const uint8_t bad_len[] = {0x10U, 0x11U, 0x22U};
    TEST_ASSERT_EQUAL_INT(-1, ota_cobs_decode(bad_len, sizeof(bad_len), dec, sizeof(dec), &out_len));

    /* Destination buffer too small */
    const uint8_t valid[] = {0x04U, 0xAAU, 0xBBU, 0xCCU};
    uint8_t tiny[2];
    TEST_ASSERT_EQUAL_INT(-1, ota_cobs_decode(valid, sizeof(valid), tiny, sizeof(tiny), &out_len));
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
    RUN_TEST(test_cobs_roundtrip_10000_random);
    RUN_TEST(test_cobs_decode_rejects_malformed);
    return UNITY_END();
}
