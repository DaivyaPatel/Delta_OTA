#include <stdint.h>
#include <string.h>
#include "ota_cobs.h"
#include "ota_crc32.h"
#include "ota_protocol.h"
#include "unity.h"

typedef struct {
    uint8_t buf[4096];
    size_t  head;
    size_t  tail;
} mem_ring_t;

static int ring_read(void *ctx, uint8_t *out, size_t max_len, uint32_t timeout_ms)
{
    (void)timeout_ms;
    mem_ring_t *r = (mem_ring_t *)ctx;
    size_t count = 0U;
    while (count < max_len && r->tail < r->head) {
        out[count++] = r->buf[r->tail++];
    }
    return (int)count;
}

static int ring_write(void *ctx, const uint8_t *data, size_t len, uint32_t timeout_ms)
{
    (void)timeout_ms;
    mem_ring_t *r = (mem_ring_t *)ctx;
    if (r->head + len > sizeof(r->buf)) {
        return -1;
    }
    memcpy(r->buf + r->head, data, len);
    r->head += len;
    return (int)len;
}

static int ring_flush(void *ctx)
{
    (void)ctx;
    return 0;
}

void setUp(void) {}
void tearDown(void) {}

static void test_send_frame_wire_encoding_and_crc(void)
{
    mem_ring_t ring = {0};
    ota_transport_t t = {
        .read = ring_read,
        .write = ring_write,
        .flush = ring_flush,
        .ctx = &ring,
    };

    ota_frame_t tx = {
        .version = OTA_PROTO_VERSION,
        .msg_type = OTA_MSG_PING,
        .seq_num = 0x1234U,
        .payload_len = 5U,
    };
    memcpy(tx.payload, "HELLO", 5U);

    TEST_ASSERT_EQUAL_INT(OTA_PROTO_OK, ota_proto_send_frame(&t, &tx, 100U));
    TEST_ASSERT_GREATER_THAN_UINT32(2U, (uint32_t)ring.head);
    TEST_ASSERT_EQUAL_HEX8(0x00U, ring.buf[ring.head - 1U]);

    /* Decode wire bytes independently to verify exact frame & CRC32 */
    uint8_t raw[OTA_PROTO_MAX_RAW_FRAME];
    size_t raw_len = 0U;
    TEST_ASSERT_EQUAL_INT(0, ota_cobs_decode(ring.buf, ring.head - 1U, raw, sizeof(raw), &raw_len));
    TEST_ASSERT_EQUAL_UINT32(OTA_PROTO_HEADER_SIZE + 5U + OTA_PROTO_TRAILER_SIZE, (uint32_t)raw_len);

    TEST_ASSERT_EQUAL_HEX8(OTA_PROTO_VERSION, raw[0]);
    TEST_ASSERT_EQUAL_HEX8(OTA_MSG_PING, raw[1]);
    TEST_ASSERT_EQUAL_HEX8(0x34U, raw[2]);
    TEST_ASSERT_EQUAL_HEX8(0x12U, raw[3]);
    TEST_ASSERT_EQUAL_HEX8(0x05U, raw[4]);
    TEST_ASSERT_EQUAL_HEX8(0x00U, raw[5]);
    TEST_ASSERT_EQUAL_UINT8_ARRAY("HELLO", &raw[6], 5U);

    uint32_t expected_crc = ota_crc32_calc(raw, OTA_PROTO_HEADER_SIZE + 5U);
    uint32_t wire_crc = (uint32_t)raw[11] |
                        ((uint32_t)raw[12] << 8U) |
                        ((uint32_t)raw[13] << 16U) |
                        ((uint32_t)raw[14] << 24U);
    TEST_ASSERT_EQUAL_HEX32(expected_crc, wire_crc);
}

static void test_recv_frame_roundtrip_and_resync(void)
{
    mem_ring_t ring = {0};
    ota_transport_t t = {
        .read = ring_read,
        .write = ring_write,
        .flush = ring_flush,
        .ctx = &ring,
    };

    /* Inject invalid COBS noise + 0x00 delimiter before the valid frame */
    const uint8_t noise[] = {0x00U, 0xFFU, 0x11U, 0x22U, 0x00U, 0x00U};
    TEST_ASSERT_EQUAL_INT((int)sizeof(noise), ring_write(&ring, noise, sizeof(noise), 100U));

    ota_frame_t tx = {
        .version = OTA_PROTO_VERSION,
        .msg_type = OTA_MSG_PATCH_CHUNK,
        .seq_num = 42U,
        .payload_len = 1024U,
    };
    for (size_t i = 0U; i < tx.payload_len; i++) {
        tx.payload[i] = (uint8_t)((i * 7U) ^ (i >> 2U));
    }
    TEST_ASSERT_EQUAL_INT(OTA_PROTO_OK, ota_proto_send_frame(&t, &tx, 100U));

    ota_frame_t rx = {0};
    TEST_ASSERT_EQUAL_INT(OTA_PROTO_OK, ota_proto_recv_frame(&t, &rx, 100U));
    TEST_ASSERT_EQUAL_HEX8(tx.version, rx.version);
    TEST_ASSERT_EQUAL_HEX8(tx.msg_type, rx.msg_type);
    TEST_ASSERT_EQUAL_UINT16(tx.seq_num, rx.seq_num);
    TEST_ASSERT_EQUAL_UINT16(tx.payload_len, rx.payload_len);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(tx.payload, rx.payload, tx.payload_len);
}

static void test_recv_frame_rejects_bitflips(void)
{
    ota_frame_t tx = {
        .version = OTA_PROTO_VERSION,
        .msg_type = OTA_MSG_OTA_START,
        .seq_num = 7U,
        .payload_len = 16U,
    };
    for (size_t i = 0U; i < tx.payload_len; i++) {
        tx.payload[i] = (uint8_t)(i + 1U);
    }

    mem_ring_t clean_ring = {0};
    ota_transport_t clean_t = {
        .read = ring_read,
        .write = ring_write,
        .flush = ring_flush,
        .ctx = &clean_ring,
    };
    TEST_ASSERT_EQUAL_INT(OTA_PROTO_OK, ota_proto_send_frame(&clean_t, &tx, 100U));

    /* Decode to raw, flip 1 bit at every byte position (header, payload, CRC), re-encode */
    uint8_t raw[OTA_PROTO_MAX_RAW_FRAME];
    size_t raw_len = 0U;
    TEST_ASSERT_EQUAL_INT(0, ota_cobs_decode(clean_ring.buf, clean_ring.head - 1U, raw, sizeof(raw), &raw_len));

    for (size_t pos = 0U; pos < raw_len; pos++) {
        uint8_t corrupted_raw[OTA_PROTO_MAX_RAW_FRAME];
        memcpy(corrupted_raw, raw, raw_len);
        corrupted_raw[pos] ^= 0x01U;

        mem_ring_t bad_ring = {0};
        ota_transport_t bad_t = {
            .read = ring_read,
            .write = ring_write,
            .flush = ring_flush,
            .ctx = &bad_ring,
        };
        size_t enc_len = ota_cobs_encode(corrupted_raw, raw_len, bad_ring.buf, sizeof(bad_ring.buf));
        TEST_ASSERT_GREATER_THAN_UINT32(0U, (uint32_t)enc_len);
        bad_ring.head = enc_len;

        ota_frame_t rx = {0};
        int rc = ota_proto_recv_frame(&bad_t, &rx, 100U);
        TEST_ASSERT_EQUAL_INT(OTA_PROTO_ERR_CRC, rc);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_send_frame_wire_encoding_and_crc);
    RUN_TEST(test_recv_frame_roundtrip_and_resync);
    RUN_TEST(test_recv_frame_rejects_bitflips);
    return UNITY_END();
}
