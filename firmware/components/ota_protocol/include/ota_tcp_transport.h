#ifndef OTA_TCP_TRANSPORT_H
#define OTA_TCP_TRANSPORT_H

#include "ota_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int sock_fd;
} ota_tcp_ctx_t;

/**
 * @brief Initialize an ota_transport_t wrapping an already-connected TCP socket fd.
 */
int ota_tcp_transport_init(ota_transport_t *transport, ota_tcp_ctx_t *ctx, int sock_fd);

#ifdef __cplusplus
}
#endif

#endif /* OTA_TCP_TRANSPORT_H */
