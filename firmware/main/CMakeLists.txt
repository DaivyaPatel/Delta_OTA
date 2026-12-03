idf_component_register(
    SRCS
        "main.c"
        "uart_transport.c"
    INCLUDE_DIRS "."
    REQUIRES app_update esp_driver_uart esp_partition esp_system ota_delta ota_journal ota_protocol
)
