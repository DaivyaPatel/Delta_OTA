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
