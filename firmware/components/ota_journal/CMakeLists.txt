idf_component_register(
    SRCS
        "src/ota_journal.c"
        "src/ota_journal_esp.c"
    INCLUDE_DIRS
        "include"
    REQUIRES ota_protocol esp_partition
)
