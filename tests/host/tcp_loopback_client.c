#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "ota_protocol.h"
#include "ota_tcp_transport.h"

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <port> <count>\n", argv[0]);
        return 2;
    }

    int port = atoi(argv[1]);
    int count = atoi(argv[2]);

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        return 1;
    }
#endif

    int sock = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        return 1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");

    if (connect(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        return 1;
    }

    ota_transport_t t;
    ota_tcp_ctx_t ctx;
    if (ota_tcp_transport_init(&t, &ctx, sock) != OTA_PROTO_OK) {
        return 1;
    }

    ota_frame_t tx = {0};
    ota_frame_t rx = {0};

    for (int i = 0; i < count; i++) {
        tx.version = OTA_PROTO_VERSION;
        tx.msg_type = OTA_MSG_PING;
        tx.seq_num = (uint16_t)i;
        tx.payload_len = 256U;
        for (size_t j = 0U; j < tx.payload_len; j++) {
            tx.payload[j] = (uint8_t)((i + j) & 0xFFU);
        }

        if (ota_proto_send_frame(&t, &tx, 2000U) != OTA_PROTO_OK) {
            return 1;
        }
        if (ota_proto_recv_frame(&t, &rx, 2000U) != OTA_PROTO_OK) {
            return 1;
        }
        if (rx.msg_type != OTA_MSG_PONG || rx.seq_num != tx.seq_num ||
            rx.payload_len != tx.payload_len || memcmp(rx.payload, tx.payload, tx.payload_len) != 0) {
            return 1;
        }
    }

#ifdef _WIN32
    closesocket((SOCKET)sock);
    WSACleanup();
#else
    close(sock);
#endif
    return 0;
}
