#include <stdarg.h>
#include "uart_transport.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static int silent_vprintf(const char *fmt, va_list args)
{
    (void)fmt;
    (void)args;
    return 0;
}

static int uart_read_cb(void *vctx, uint8_t *buf, size_t max_len, uint32_t timeout_ms)
{
    ota_uart_ctx_t *ctx = (ota_uart_ctx_t *)vctx;
    TickType_t ticks = (timeout_ms == UINT32_MAX) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    int n = uart_read_bytes(ctx->port, buf, max_len, ticks);
    return (n < 0) ? -1 : n;
}

static int uart_write_cb(void *vctx, const uint8_t *data, size_t len, uint32_t timeout_ms)
{
    (void)timeout_ms;
    ota_uart_ctx_t *ctx = (ota_uart_ctx_t *)vctx;
    int n = uart_write_bytes(ctx->port, (const char *)data, len);
    return (n < 0) ? -1 : n;
}

static int uart_flush_cb(void *vctx)
{
    ota_uart_ctx_t *ctx = (ota_uart_ctx_t *)vctx;
    esp_err_t err = uart_wait_tx_done(ctx->port, pdMS_TO_TICKS(1000));
    return (err == ESP_OK) ? 0 : -1;
}

esp_err_t ota_uart_transport_init(ota_transport_t *transport,
                                  ota_uart_ctx_t *ctx,
                                  uart_port_t port,
                                  int baud_rate,
                                  int tx_pin,
                                  int rx_pin,
                                  bool suppress_logs)
{
    if (transport == NULL || ctx == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (suppress_logs) {
        uart_wait_tx_done(port, pdMS_TO_TICKS(200));
        esp_log_level_set("*", ESP_LOG_NONE);
        esp_log_set_vprintf(silent_vprintf);
    }

    uart_config_t cfg = {
        .baud_rate = baud_rate,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    esp_err_t err = uart_driver_install(port, 4096, 2048, 0, NULL, 0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    err = uart_param_config(port, &cfg);
    if (err != ESP_OK) {
        return err;
    }

    if (tx_pin >= 0 && rx_pin >= 0) {
        err = uart_set_pin(port, tx_pin, rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        if (err != ESP_OK) {
            return err;
        }
    }

    uart_flush_input(port);

    ctx->port = port;
    ctx->baud_rate = baud_rate;
    ctx->suppress_logs = suppress_logs;

    transport->read = uart_read_cb;
    transport->write = uart_write_cb;
    transport->flush = uart_flush_cb;
    transport->ctx = ctx;
    return ESP_OK;
}
