# ESP-IDF project — the ESP32-S3 mesh + audio node.
#
# Pulls in the portable core (../core) and the S3 platform backends (../platform/esp32s3) as
# out-of-tree components. Build:
#   . $HOME/esp/esp-idf/export.sh
#   idf.py set-target esp32s3
#   idf.py build
cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_SOURCE_DIR}/../core"
    "${CMAKE_CURRENT_SOURCE_DIR}/../platform/esp32s3"
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Project mbedtls user config — enables PSA PBKDF2-HMAC + CCM (for core/src/crypto.c).
idf_build_set_property(COMPILE_DEFINITIONS "MBEDTLS_USER_CONFIG_FILE=\"omi_mbedtls_config.h\"" APPEND)
idf_build_set_property(COMPILE_OPTIONS "-I${CMAKE_CURRENT_SOURCE_DIR}/config" APPEND)

project(mesh-node)
