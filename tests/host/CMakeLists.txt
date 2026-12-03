cmake_minimum_required(VERSION 3.16)
project(delta_ota_host_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

enable_testing()

add_library(unity STATIC
    unity/unity.c
)
target_include_directories(unity PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/unity)

set(HOST_COMPILE_FLAGS -Wall -Wextra -Werror)
if(NOT WIN32 AND (CMAKE_C_COMPILER_ID MATCHES "Clang|GNU"))
    list(APPEND HOST_COMPILE_FLAGS -fsanitize=address,undefined)
    set(HOST_LINK_FLAGS -fsanitize=address,undefined)
endif()

add_executable(test_sanity test_sanity.c)
target_link_libraries(test_sanity PRIVATE unity)
target_compile_options(test_sanity PRIVATE ${HOST_COMPILE_FLAGS})
if(DEFINED HOST_LINK_FLAGS)
    target_link_options(test_sanity PRIVATE ${HOST_LINK_FLAGS})
endif()
add_test(NAME sanity COMMAND test_sanity)

set(OTA_PROTO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/components/ota_protocol)

add_library(ota_protocol STATIC
    ${OTA_PROTO_DIR}/src/ota_crc32.c
    ${OTA_PROTO_DIR}/src/ota_cobs.c
    ${OTA_PROTO_DIR}/src/ota_protocol.c
    ${OTA_PROTO_DIR}/src/ota_tcp_transport.c
)
target_include_directories(ota_protocol PUBLIC ${OTA_PROTO_DIR}/include)
target_compile_options(ota_protocol PRIVATE ${HOST_COMPILE_FLAGS})
if(WIN32)
    target_link_libraries(ota_protocol PUBLIC ws2_32)
endif()

add_executable(tcp_loopback_client tcp_loopback_client.c)
target_link_libraries(tcp_loopback_client PRIVATE ota_protocol)
target_compile_options(tcp_loopback_client PRIVATE ${HOST_COMPILE_FLAGS})
if(DEFINED HOST_LINK_FLAGS)
    target_link_options(tcp_loopback_client PRIVATE ${HOST_LINK_FLAGS})
endif()

add_executable(test_crc32 test_crc32.c)
target_link_libraries(test_crc32 PRIVATE unity ota_protocol)
target_compile_options(test_crc32 PRIVATE ${HOST_COMPILE_FLAGS})
if(DEFINED HOST_LINK_FLAGS)
    target_link_options(test_crc32 PRIVATE ${HOST_LINK_FLAGS})
endif()
add_test(NAME crc32 COMMAND test_crc32)

add_executable(test_cobs test_cobs.c)
target_link_libraries(test_cobs PRIVATE unity ota_protocol)
target_compile_options(test_cobs PRIVATE ${HOST_COMPILE_FLAGS})
if(DEFINED HOST_LINK_FLAGS)
    target_link_options(test_cobs PRIVATE ${HOST_LINK_FLAGS})
endif()
add_test(NAME cobs COMMAND test_cobs)

add_executable(test_protocol test_protocol.c)
target_link_libraries(test_protocol PRIVATE unity ota_protocol)
target_compile_options(test_protocol PRIVATE ${HOST_COMPILE_FLAGS})
if(DEFINED HOST_LINK_FLAGS)
    target_link_options(test_protocol PRIVATE ${HOST_LINK_FLAGS})
endif()
add_test(NAME protocol COMMAND test_protocol)

set(OTA_JOURNAL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/components/ota_journal)

add_library(ota_journal STATIC
    ${OTA_JOURNAL_DIR}/src/ota_journal.c
)
target_include_directories(ota_journal PUBLIC ${OTA_JOURNAL_DIR}/include)
target_link_libraries(ota_journal PUBLIC ota_protocol)
target_compile_options(ota_journal PRIVATE ${HOST_COMPILE_FLAGS})

add_executable(test_journal test_journal.c)
target_link_libraries(test_journal PRIVATE unity ota_journal)
target_compile_options(test_journal PRIVATE ${HOST_COMPILE_FLAGS})
if(DEFINED HOST_LINK_FLAGS)
    target_link_options(test_journal PRIVATE ${HOST_LINK_FLAGS})
endif()
add_test(NAME journal COMMAND test_journal)

set(OTA_DELTA_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/components/ota_delta)

add_library(ota_delta STATIC
    ${OTA_DELTA_DIR}/src/sdelta_lzss.c
    ${OTA_DELTA_DIR}/src/sdelta_apply.c
)
target_include_directories(ota_delta PUBLIC ${OTA_DELTA_DIR}/include)
target_link_libraries(ota_delta PUBLIC ota_protocol)
target_compile_options(ota_delta PRIVATE ${HOST_COMPILE_FLAGS})

add_executable(test_delta test_delta.c)
target_link_libraries(test_delta PRIVATE unity ota_delta)
target_compile_options(test_delta PRIVATE ${HOST_COMPILE_FLAGS})
if(DEFINED HOST_LINK_FLAGS)
    target_link_options(test_delta PRIVATE ${HOST_LINK_FLAGS})
endif()
add_test(NAME delta COMMAND test_delta)

add_executable(sdelta_apply_cli sdelta_apply_cli.c)
target_link_libraries(sdelta_apply_cli PRIVATE ota_delta)
target_compile_options(sdelta_apply_cli PRIVATE ${HOST_COMPILE_FLAGS})
if(DEFINED HOST_LINK_FLAGS)
    target_link_options(sdelta_apply_cli PRIVATE ${HOST_LINK_FLAGS})
endif()
