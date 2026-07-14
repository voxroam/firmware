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

# Echo/noise backend. `espsr` (default) = Espressif esp-sr bare AEC; `none` = no cancellation.
# Explicit selection with a stated default, not a silent one — and the choice is load-bearing
# twice over:
#   safety:    `none` with full-duplex open-mic in a shared speaker/mic shell WILL feed back.
#              Correct only for PTT/half-duplex or physically separated transducers.
#   licensing: esp-sr's "ESPRESSIF MIT License" is field-of-use limited to Espressif products,
#              which is GPLv3-incompatible; an espsr image relies on the section 7 additional
#              permission in ../LICENSE-EXCEPTION.txt. `none` links no esp-sr and needs no
#              exception. That is why the backend is a separate component and not a #ifdef:
#              a directory that is never added is a dependency that is never resolved.
set(OMI_AEC "espsr" CACHE STRING "Echo/noise backend: espsr | none")
set_property(CACHE OMI_AEC PROPERTY STRINGS "espsr" "none")

set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_SOURCE_DIR}/../core"
    "${CMAKE_CURRENT_SOURCE_DIR}/../platform/esp32s3"
)

if(OMI_AEC STREQUAL "espsr")
    list(APPEND EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/../platform/esp32s3_espsr")
    message(STATUS "OMI_AEC=espsr — esp-sr AEC backend (image relies on LICENSE-EXCEPTION.txt)")
elseif(OMI_AEC STREQUAL "none")
    message(WARNING "OMI_AEC=none — NO echo cancellation is linked. Full-duplex open-mic in a "
                    "shared speaker/mic shell will feed back. Intended for PTT/half-duplex or "
                    "physically separated mic and speaker.")
else()
    message(FATAL_ERROR "OMI_AEC must be 'espsr' or 'none', got '${OMI_AEC}'. No default is "
                        "guessed: the choice affects both feedback safety and licensing.")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

if(OMI_AEC STREQUAL "espsr")
    idf_build_set_property(COMPILE_DEFINITIONS "OMI_AEC_ESPSR" APPEND)
endif()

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
