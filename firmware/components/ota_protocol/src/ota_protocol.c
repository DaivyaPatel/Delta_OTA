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

int ota_proto_recv_frame(const ota_transport_t *transport,
                         ota_frame_t *frame,
                         uint32_t timeout_ms)
{
    (void)transport;
    (void)frame;
    (void)timeout_ms;
    return OTA_PROTO_ERR_ARG;
}
