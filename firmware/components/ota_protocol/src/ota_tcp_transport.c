#include "ota_tcp_transport.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#elif defined(ESP_PLATFORM)
#include <errno.h>
#include <sys/time.h>
#include "lwip/sockets.h"
#else
#include <errno.h>
#include <sys/socket.h>
#include <sys/time.h>
#endif

static int tcp_read_cb(void *vctx, uint8_t *buf, size_t max_len, uint32_t timeout_ms)
{
    ota_tcp_ctx_t *ctx = (ota_tcp_ctx_t *)vctx;
    if (ctx == NULL || ctx->sock_fd < 0) {
        return -1;
    }

#ifdef _WIN32
    DWORD tv = (DWORD)timeout_ms;
    setsockopt((SOCKET)ctx->sock_fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    int n = recv((SOCKET)ctx->sock_fd, (char *)buf, (int)max_len, 0);
    if (n == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err == WSAETIMEDOUT) {
            return 0;
        }
        return -1;
    }
    return (n == 0) ? -1 : n;
#else
    struct timeval tv;
    tv.tv_sec = (long)(timeout_ms / 1000U);
    tv.tv_usec = (long)((timeout_ms % 1000U) * 1000U);
    setsockopt(ctx->sock_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ssize_t n = recv(ctx->sock_fd, buf, max_len, 0);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return 0;
        }
        return -1;
    }
    return (n == 0) ? -1 : (int)n;
#endif
}

static int tcp_write_cb(void *vctx, const uint8_t *data, size_t len, uint32_t timeout_ms)
{
    (void)timeout_ms;
    ota_tcp_ctx_t *ctx = (ota_tcp_ctx_t *)vctx;
    if (ctx == NULL || ctx->sock_fd < 0) {
        return -1;
    }

#ifdef _WIN32
    int n = send((SOCKET)ctx->sock_fd, (const char *)data, (int)len, 0);
    return (n == SOCKET_ERROR) ? -1 : n;
#else
    ssize_t n = send(ctx->sock_fd, data, len, 0);
    return (n < 0) ? -1 : (int)n;
#endif
}

static int tcp_flush_cb(void *vctx)
{
    (void)vctx;
    return 0;
}

int ota_tcp_transport_init(ota_transport_t *transport, ota_tcp_ctx_t *ctx, int sock_fd)
{
    if (transport == NULL || ctx == NULL || sock_fd < 0) {
        return OTA_PROTO_ERR_ARG;
    }
    ctx->sock_fd = sock_fd;
    transport->read = tcp_read_cb;
    transport->write = tcp_write_cb;
    transport->flush = tcp_flush_cb;
    transport->ctx = ctx;
    return OTA_PROTO_OK;
}
