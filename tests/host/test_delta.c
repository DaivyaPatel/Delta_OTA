#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ota_crc32.h"
#include "sdelta_apply.h"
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

typedef struct {
    const uint8_t *old_buf;
    size_t         old_len;
    uint8_t        dst_buf[16384];
    size_t         dst_written;
    uint32_t       commit_count;
    uint32_t       last_target_off;
    uint32_t       last_patch_off;
    uint32_t       last_crc;
} mem_delta_io_t;

static int mem_src_read(void *vctx, uint32_t offset, uint8_t *buf, size_t len)
{
    mem_delta_io_t *io = (mem_delta_io_t *)vctx;
    if (offset + len > io->old_len) {
        return -1;
    }
    memcpy(buf, io->old_buf + offset, len);
    return 0;
}

static int mem_dst_write_sector(void *vctx, uint32_t target_offset, const uint8_t *data, size_t len)
{
    mem_delta_io_t *io = (mem_delta_io_t *)vctx;
    TEST_ASSERT_EQUAL_UINT32(0U, target_offset % SDELTA_SECTOR_SIZE);
    TEST_ASSERT_TRUE(target_offset + len <= sizeof(io->dst_buf));
    memcpy(io->dst_buf + target_offset, data, len);
    if (target_offset + len > io->dst_written) {
        io->dst_written = target_offset + len;
    }
    return 0;
}

static int mem_on_committed(void *vctx,
                            uint32_t committed_target_offset,
                            uint32_t committed_patch_offset,
                            uint32_t running_crc32)
{
    mem_delta_io_t *io = (mem_delta_io_t *)vctx;
    io->commit_count++;
    io->last_target_off = committed_target_offset;
    io->last_patch_off = committed_patch_offset;
    io->last_crc = running_crc32;
    return 0;
}

void setUp(void) {}
void tearDown(void) {}

static void test_sdelta_header_sizes(void)
{
    TEST_ASSERT_EQUAL_UINT32(24U, (uint32_t)sizeof(sdelta_header_t));
    TEST_ASSERT_EQUAL_UINT32(6U, (uint32_t)sizeof(sdelta_block_hdr_t));
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(1056U, (uint32_t)sizeof(sdelta_lzss_dec_t));
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(16384U, (uint32_t)sizeof(sdelta_ctx_t));
}

static void test_lzss_decompress_streaming_chunks(void)
{
    const uint8_t comp[] = {0xA0U, 0xD0U, 0xA8U, 0x60U, 0x08U, 0xC0U};
    out_buf_t ob = {0};
    sdelta_lzss_dec_t dec;
    sdelta_lzss_dec_init(&dec);

    for (size_t i = 0U; i < sizeof(comp); i++) {
        TEST_ASSERT_EQUAL_INT(0, sdelta_lzss_dec_feed(&dec, &comp[i], 1U, emit_cb, &ob));
    }

    TEST_ASSERT_EQUAL_UINT32(9U, (uint32_t)ob.len);
    TEST_ASSERT_EQUAL_UINT8_ARRAY("ABCABCABC", ob.buf, 9U);
}

static void put_u16_le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8U) & 0xFFU);
}

static void put_u32_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8U) & 0xFFU);
    p[2] = (uint8_t)((v >> 16U) & 0xFFU);
    p[3] = (uint8_t)((v >> 24U) & 0xFFU);
}

static void test_sdelta_apply_copy_add_insert_and_chunk_sizes(void)
{
    /* Build 5000-byte old image (> 1 sector) and 4200-byte new image */
    uint8_t old_img[5000];
    uint8_t new_img[4200];
    for (size_t i = 0U; i < sizeof(old_img); i++) {
        old_img[i] = (uint8_t)((i * 3U) ^ 0x55U);
    }
    old_img[4000] = 0xFFU; /* Test 0xFF + 0x02 == 0x01 wraparound */

    /* Sector 0 (4096 bytes): 3000B COPY from 0 + 1000B INSERT + 96B ADD from 4000 */
    memcpy(new_img, old_img, 3000U);
    for (size_t i = 0U; i < 1000U; i++) {
        new_img[3000U + i] = (uint8_t)(i & 0xFFU);
    }
    for (size_t i = 0U; i < 96U; i++) {
        new_img[4000U + i] = (uint8_t)(old_img[4000U + i] + 2U);
    }
    /* Sector 1 (104 bytes): 104B COPY from 4100 */
    memcpy(new_img + 4096U, old_img + 4100U, 104U);

    uint32_t old_crc = ota_crc32_calc(old_img, sizeof(old_img));
    uint32_t new_crc = ota_crc32_calc(new_img, sizeof(new_img));

    uint8_t patch[4096];
    size_t p = 0U;
    /* File header */
    put_u32_le(patch + p, SDELTA_MAGIC); p += 4U;
    put_u16_le(patch + p, SDELTA_VERSION); p += 2U;
    put_u16_le(patch + p, 0U); p += 2U;
    put_u32_le(patch + p, sizeof(old_img)); p += 4U;
    put_u32_le(patch + p, old_crc); p += 4U;
    put_u32_le(patch + p, sizeof(new_img)); p += 4U;
    put_u32_le(patch + p, new_crc); p += 4U;

    /* Block 0 ops (raw) */
    uint8_t blk0_ops[1200];
    size_t b0 = 0U;
    blk0_ops[b0++] = SDELTA_OP_COPY;
    put_u32_le(blk0_ops + b0, 0U); b0 += 4U;
    put_u16_le(blk0_ops + b0, 3000U); b0 += 2U;
    blk0_ops[b0++] = SDELTA_OP_INSERT;
    put_u16_le(blk0_ops + b0, 1000U); b0 += 2U;
    memcpy(blk0_ops + b0, new_img + 3000U, 1000U); b0 += 1000U;
    blk0_ops[b0++] = SDELTA_OP_ADD;
    put_u32_le(blk0_ops + b0, 4000U); b0 += 4U;
    put_u16_le(blk0_ops + b0, 96U); b0 += 2U;
    memset(blk0_ops + b0, 2U, 96U); b0 += 96U;
    blk0_ops[b0++] = SDELTA_OP_END;

    put_u16_le(patch + p, 4096U); p += 2U;
    put_u16_le(patch + p, (uint16_t)b0); p += 2U;
    patch[p++] = 0x00U;
    patch[p++] = 0x00U;
    memcpy(patch + p, blk0_ops, b0); p += b0;

    /* Block 1 ops (raw) */
    uint8_t blk1_ops[16];
    size_t b1 = 0U;
    blk1_ops[b1++] = SDELTA_OP_COPY;
    put_u32_le(blk1_ops + b1, 4100U); b1 += 4U;
    put_u16_le(blk1_ops + b1, 104U); b1 += 2U;
    blk1_ops[b1++] = SDELTA_OP_END;

    put_u16_le(patch + p, 104U); p += 2U;
    put_u16_le(patch + p, (uint16_t)b1); p += 2U;
    patch[p++] = 0x00U;
    patch[p++] = 0x00U;
    memcpy(patch + p, blk1_ops, b1); p += b1;

    const size_t chunk_sizes[] = {1U, 7U, 1016U};
    for (size_t c = 0U; c < 3U; c++) {
        mem_delta_io_t mem_io = {
            .old_buf = old_img,
            .old_len = sizeof(old_img),
        };
        sdelta_io_t io = {
            .src_read = mem_src_read,
            .dst_write_sector = mem_dst_write_sector,
            .on_sector_committed = mem_on_committed,
            .ctx = &mem_io,
        };
        static sdelta_ctx_t ctx;
        TEST_ASSERT_EQUAL_INT(SDELTA_OK, sdelta_init(&ctx, &io, sizeof(old_img), old_crc));

        int rc = SDELTA_OK;
        for (size_t off = 0U; off < p; off += chunk_sizes[c]) {
            size_t take = (p - off < chunk_sizes[c]) ? (p - off) : chunk_sizes[c];
            rc = sdelta_feed(&ctx, patch + off, take);
            if (off + take < p) {
                TEST_ASSERT_EQUAL_INT(SDELTA_OK, rc);
            }
        }
        TEST_ASSERT_EQUAL_INT(SDELTA_DONE, rc);
        TEST_ASSERT_EQUAL_UINT32(sizeof(new_img), (uint32_t)mem_io.dst_written);
        TEST_ASSERT_EQUAL_UINT32(2U, mem_io.commit_count);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(new_img, mem_io.dst_buf, sizeof(new_img));
        TEST_ASSERT_EQUAL_HEX8(0x01U, mem_io.dst_buf[4000]); /* 0xFF + 0x02 == 0x01 */
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sdelta_header_sizes);
    RUN_TEST(test_lzss_decompress_streaming_chunks);
    RUN_TEST(test_sdelta_apply_copy_add_insert_and_chunk_sizes);
    return UNITY_END();
}
