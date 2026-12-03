idf_component_register(
    SRCS
        "src/sdelta_lzss.c"
        "src/sdelta_apply.c"
    INCLUDE_DIRS
        "include"
    REQUIRES ota_protocol
)
