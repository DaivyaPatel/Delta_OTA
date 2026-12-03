#include "ota_protocol.h"
#include "ota_cobs.h"
#include "ota_crc32.h"

/* Stubs implemented in T2.2.2 and T2.2.3 */
int ota_proto_send_frame(const ota_transport_t *transport,
                         const ota_frame_t *frame,
                         uint32_t timeout_ms)
{
    (void)transport;
    (void)frame;
    (void)timeout_ms;
    return OTA_PROTO_ERR_ARG;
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
