# ESP-IDF project — the ESP32-S3 mesh + audio node.
#
# Pulls in the portable core (../core) and the S3 platform backends (../platform/esp32s3) as
# out-of-tree components. Build:
#   . $HOME/esp/esp-idf/export.sh
#   idf.py set-target esp32s3
#   idf.py build
cmake_minimum_required(VERSION 3.16)

# Hardware target for this node build (see ../targets/). This repo's node is the reference
# DevKitC digital board; build another with -DOMI_BOARD=xiao-digital (or devkitc-analog).
# Explicit selection, not a silent default — the platform component errors if this is unset.
set(OMI_BOARD "devkitc-digital" CACHE STRING "OMI hardware board target (targets/board_*.h)")

set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_SOURCE_DIR}/../core"
    "${CMAKE_CURRENT_SOURCE_DIR}/../platform/esp32s3"
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Project mbedtls user config — enables PSA PBKDF2-HMAC + CCM (for core/src/crypto.c).
idf_build_set_property(COMPILE_DEFINITIONS "MBEDTLS_USER_CONFIG_FILE=\"omi_mbedtls_config.h\"" APPEND)
idf_build_set_property(COMPILE_OPTIONS "-I${CMAKE_CURRENT_SOURCE_DIR}/config" APPEND)

# Weak-board brownout mitigation: `idf.py -DLOW_TX_POWER=1 build` caps WiFi TX power after start so
# a power-marginal board survives the radio current spike. Bench-only (cm range); do NOT ship it —
# it cuts real range. Product build: omit / -DLOW_TX_POWER=0.
if(LOW_TX_POWER)
    idf_build_set_property(COMPILE_DEFINITIONS "LOW_TX_POWER" APPEND)
    message(STATUS "LOW_TX_POWER set — capping WiFi TX power for a power-marginal board")
endif()

project(mesh-node)
