cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components")

if(DEFINED ENV{DELTA_OTA_FW_VERSION})
    add_compile_definitions(FW_VERSION_STR="$ENV{DELTA_OTA_FW_VERSION}")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(delta_ota)
