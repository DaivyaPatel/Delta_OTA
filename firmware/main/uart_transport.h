#ifndef UART_TRANSPORT_H
#define UART_TRANSPORT_H

#include "driver/uart.h"
#include "esp_err.h"
#include "ota_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uart_port_t port;
    int         baud_rate;
    bool        suppress_logs;
} ota_uart_ctx_t;

esp_err_t ota_uart_transport_init(ota_transport_t *transport,
                                  ota_uart_ctx_t *ctx,
                                  uart_port_t port,
                                  int baud_rate,
                                  int tx_pin,
                                  int rx_pin,
                                  bool suppress_logs);

#ifdef __cplusplus
}
#endif

#endif /* UART_TRANSPORT_H */
