#include <stdbool.h>
#include <string.h>
#include "ota_protocol.h"
#include "ota_cobs.h"
#include "ota_crc32.h"

static void write_u16_le(uint8_t *dst, uint16_t val)
{
    dst[0] = (uint8_t)(val & 0xFFU);
    dst[1] = (uint8_t)((val >> 8U) & 0xFFU);
}

static void write_u32_le(uint8_t *dst, uint32_t val)
{
    dst[0] = (uint8_t)(val & 0xFFU);
    dst[1] = (uint8_t)((val >> 8U) & 0xFFU);
    dst[2] = (uint8_t)((val >> 16U) & 0xFFU);
    dst[3] = (uint8_t)((val >> 24U) & 0xFFU);
}

int ota_proto_send_frame(const ota_transport_t *transport,
                         const ota_frame_t *frame,
                         uint32_t timeout_ms)
{
    if (transport == NULL || transport->write == NULL || frame == NULL) {
        return OTA_PROTO_ERR_ARG;
    }
    if (frame->payload_len > OTA_PROTO_MAX_PAYLOAD) {
        return OTA_PROTO_ERR_ARG;
    }

    uint8_t raw[OTA_PROTO_MAX_RAW_FRAME];
    uint8_t wire[OTA_COBS_MAX_ENCODED_SIZE(OTA_PROTO_MAX_RAW_FRAME)];

    raw[0] = frame->version ? frame->version : OTA_PROTO_VERSION;
    raw[1] = frame->msg_type;
    write_u16_le(&raw[2], frame->seq_num);
    write_u16_le(&raw[4], frame->payload_len);

    if (frame->payload_len > 0U) {
        memcpy(&raw[OTA_PROTO_HEADER_SIZE], frame->payload, frame->payload_len);
    }

    size_t body_len = OTA_PROTO_HEADER_SIZE + (size_t)frame->payload_len;
    uint32_t crc = ota_crc32_calc(raw, body_len);
    write_u32_le(&raw[body_len], crc);

    size_t wire_len = ota_cobs_encode(raw, body_len + OTA_PROTO_TRAILER_SIZE, wire, sizeof(wire));
    if (wire_len == 0U) {
        return OTA_PROTO_ERR_FRAME;
    }

    size_t sent = 0U;
    while (sent < wire_len) {
        int n = transport->write(transport->ctx, wire + sent, wire_len - sent, timeout_ms);
        if (n <= 0) {
            return (n == 0) ? OTA_PROTO_ERR_TIMEOUT : OTA_PROTO_ERR_IO;
        }
        sent += (size_t)n;
    }

    if (transport->flush != NULL) {
        if (transport->flush(transport->ctx) < 0) {
            return OTA_PROTO_ERR_IO;
        }
    }

    return OTA_PROTO_OK;
}

static uint16_t read_u16_le(const uint8_t *src)
{
    return (uint16_t)src[0] | ((uint16_t)src[1] << 8U);
}

static uint32_t read_u32_le(const uint8_t *src)
{
    return (uint32_t)src[0] |
           ((uint32_t)src[1] << 8U) |
           ((uint32_t)src[2] << 16U) |
           ((uint32_t)src[3] << 24U);
}

int ota_proto_recv_frame(const ota_transport_t *transport,
                         ota_frame_t *frame,
                         uint32_t timeout_ms)
{
    if (transport == NULL || transport->read == NULL || frame == NULL) {
        return OTA_PROTO_ERR_ARG;
    }

    uint8_t wire[OTA_COBS_MAX_ENCODED_SIZE(OTA_PROTO_MAX_RAW_FRAME)];
    uint8_t raw[OTA_PROTO_MAX_RAW_FRAME];

    for (;;) {
        size_t wire_len = 0U;
        bool overflow = false;

        for (;;) {
            uint8_t byte = 0U;
            int n = transport->read(transport->ctx, &byte, 1U, timeout_ms);
            if (n < 0) {
                return OTA_PROTO_ERR_IO;
            }
            if (n == 0) {
                return OTA_PROTO_ERR_TIMEOUT;
            }
            if (byte == 0x00U) {
                break;
            }
            if (!overflow) {
                if (wire_len < sizeof(wire) - 1U) {
                    wire[wire_len++] = byte;
                } else {
                    overflow = true;
                }
            }
        }

        /* Empty delimiter or oversized noise segment: resynchronize on next delimiter */
        if (wire_len == 0U || overflow) {
            continue;
        }

        size_t raw_len = 0U;
        if (ota_cobs_decode(wire, wire_len, raw, sizeof(raw), &raw_len) != 0) {
            /* Invalid COBS block (e.g. leading UART/boot noise before delimiter): resync */
            continue;
        }

        if (raw_len < (OTA_PROTO_HEADER_SIZE + OTA_PROTO_TRAILER_SIZE)) {
            continue;
        }

        size_t body_len = raw_len - OTA_PROTO_TRAILER_SIZE;
        uint32_t expected_crc = ota_crc32_calc(raw, body_len);
        uint32_t actual_crc = read_u32_le(&raw[body_len]);
        if (expected_crc != actual_crc) {
            return OTA_PROTO_ERR_CRC;
        }

        uint16_t payload_len = read_u16_le(&raw[4]);
        if (payload_len > OTA_PROTO_MAX_PAYLOAD ||
            body_len != (OTA_PROTO_HEADER_SIZE + (size_t)payload_len)) {
            return OTA_PROTO_ERR_FRAME;
        }

        if (raw[0] != OTA_PROTO_VERSION) {
            return OTA_PROTO_ERR_FRAME;
        }

        frame->version = raw[0];
        frame->msg_type = raw[1];
        frame->seq_num = read_u16_le(&raw[2]);
        frame->payload_len = payload_len;
        if (payload_len > 0U) {
            memcpy(frame->payload, &raw[OTA_PROTO_HEADER_SIZE], payload_len);
        }
        return OTA_PROTO_OK;
    }
}
