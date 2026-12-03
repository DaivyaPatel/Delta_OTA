idf_component_register(
    SRCS
        "src/ota_crc32.c"
        "src/ota_cobs.c"
        "src/ota_protocol.c"
        "src/ota_tcp_transport.c"
    INCLUDE_DIRS
        "include"
    REQUIRES lwip
)
