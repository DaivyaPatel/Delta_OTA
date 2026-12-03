#ifndef OTA_PROTOCOL_H
#define OTA_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTA_PROTO_VERSION       0x01U
#define OTA_PROTO_MAX_PAYLOAD   1024U
#define OTA_PROTO_HEADER_SIZE   6U
#define OTA_PROTO_TRAILER_SIZE  4U
#define OTA_PROTO_MAX_RAW_FRAME (OTA_PROTO_HEADER_SIZE + OTA_PROTO_MAX_PAYLOAD + OTA_PROTO_TRAILER_SIZE)

typedef enum {
    OTA_PROTO_OK          = 0,
    OTA_PROTO_ERR_ARG     = -1,
    OTA_PROTO_ERR_TIMEOUT = -2,
    OTA_PROTO_ERR_IO      = -3,
    OTA_PROTO_ERR_FRAME   = -4,
    OTA_PROTO_ERR_CRC     = -5,
} ota_proto_err_t;

typedef enum {
    OTA_MSG_HELLO           = 0x01U,
    OTA_MSG_HELLO_ACK       = 0x02U,
    OTA_MSG_OTA_START       = 0x03U,
    OTA_MSG_OTA_RESUME_INFO = 0x04U,
    OTA_MSG_PATCH_CHUNK     = 0x05U,
    OTA_MSG_CHUNK_ACK       = 0x06U,
    OTA_MSG_CHUNK_NACK      = 0x07U,
    OTA_MSG_OTA_FINISH      = 0x08U,
    OTA_MSG_CRASH_REPORT    = 0x09U,
    OTA_MSG_CRASH_ACK       = 0x0AU,
    OTA_MSG_PING            = 0x0BU,
    OTA_MSG_PONG            = 0x0CU,
} ota_msg_type_t;

/**
 * @brief Transport-agnostic byte-stream interface.
 *
 * read()  returns bytes read (>0), 0 on timeout, or <0 on I/O error.
 * write() returns bytes written (>0), or <0 on I/O error.
 * flush() returns 0 on success, or <0 on I/O error.
 */
typedef struct {
    int (*read)(void *ctx, uint8_t *buf, size_t max_len, uint32_t timeout_ms);
    int (*write)(void *ctx, const uint8_t *data, size_t len, uint32_t timeout_ms);
    int (*flush)(void *ctx);
    void *ctx;
} ota_transport_t;

typedef struct {
    uint8_t  version;
    uint8_t  msg_type;
    uint16_t seq_num;
    uint16_t payload_len;
    uint8_t  payload[OTA_PROTO_MAX_PAYLOAD];
} ota_frame_t;

/**
 * @brief Encode and transmit an OTA frame over the given transport.
 */
int ota_proto_send_frame(const ota_transport_t *transport,
                         const ota_frame_t *frame,
                         uint32_t timeout_ms);

/**
 * @brief Receive and decode one valid COBS+CRC32 frame from the transport.
 *
 * Discards leading noise bytes before a 0x00 delimiter to resynchronize.
 */
int ota_proto_recv_frame(const ota_transport_t *transport,
                         ota_frame_t *frame,
                         uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* OTA_PROTOCOL_H */
