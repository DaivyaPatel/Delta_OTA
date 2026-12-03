idf_component_register(
    SRCS
        "main.c"
        "uart_transport.c"
        "poison_faults.c"
    INCLUDE_DIRS "."
    REQUIRES app_update esp_driver_uart esp_partition esp_system ota_delta ota_engine ota_journal ota_protocol ota_supervisor
)

if(DEFINED ENV{DELTA_OTA_FW_VERSION})
    target_compile_definitions(${COMPONENT_LIB} PRIVATE FW_VERSION_STR="$ENV{DELTA_OTA_FW_VERSION}")
endif()

if(DEFINED ENV{DELTA_OTA_POISON})
    target_compile_definitions(${COMPONENT_LIB} PRIVATE $ENV{DELTA_OTA_POISON}=1)
endif()
