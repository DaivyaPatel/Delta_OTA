#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sdelta_format.h"
#include "sdelta_lzss.h"
#include "unity.h"

typedef struct {
    uint8_t buf[65536];
    size_t  len;
} out_buf_t;

static int emit_cb(void *vctx, uint8_t byte)
{
    out_buf_t *ob = (out_buf_t *)vctx;
    if (ob->len >= sizeof(ob->buf)) {
        return -1;
    }
    ob->buf[ob->len++] = byte;
    return 0;
}

void setUp(void) {}
void tearDown(void) {}

static void test_sdelta_header_sizes(void)
{
    TEST_ASSERT_EQUAL_UINT32(24U, (uint32_t)sizeof(sdelta_header_t));
    TEST_ASSERT_EQUAL_UINT32(6U, (uint32_t)sizeof(sdelta_block_hdr_t));
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(1056U, (uint32_t)sizeof(sdelta_lzss_dec_t));
}

static void test_lzss_decompress_streaming_chunks(void)
{
    /* Hand-crafted LZSS stream: literal 'A', 'B', 'C', then back-ref dist=2 (3 back), len=6 -> "ABCABCABC" */
    /* Tokens:
     * 1 'A' (9 bits): 1 01000001
     * 1 'B' (9 bits): 1 01000010
     * 1 'C' (9 bits): 1 01000011
     * 0 dist=2 (10 bits: 00 00000010), len=6-3=3 (4 bits: 0011) -> 15 bits
     * Total: 42 bits -> 6 bytes (padded with 6 zero bits)
     * Bits: 10100000 11010000 10101000 01100000 00001000 11000000
     * Hex:  0xA0     0xD0     0xA8     0x60     0x08     0xC0
     */
    const uint8_t comp[] = {0xA0U, 0xD0U, 0xA8U, 0x60U, 0x08U, 0xC0U};
    out_buf_t ob = {0};
    sdelta_lzss_dec_t dec;
    sdelta_lzss_dec_init(&dec);

    /* Feed 1 byte at a time */
    for (size_t i = 0U; i < sizeof(comp); i++) {
        TEST_ASSERT_EQUAL_INT(0, sdelta_lzss_dec_feed(&dec, &comp[i], 1U, emit_cb, &ob));
    }

    TEST_ASSERT_EQUAL_UINT32(9U, (uint32_t)ob.len);
    TEST_ASSERT_EQUAL_UINT8_ARRAY("ABCABCABC", ob.buf, 9U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sdelta_header_sizes);
    RUN_TEST(test_lzss_decompress_streaming_chunks);
    return UNITY_END();
}
