idf_component_register(
    SRCS
        "src/ota_journal.c"
    INCLUDE_DIRS
        "include"
    REQUIRES ota_protocol
)
