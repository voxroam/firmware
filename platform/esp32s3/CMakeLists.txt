# ESP32-S3 platform port backends (implements the core's omi/ports.h).
#
# esp_wifi provides ESP-NOW; esp_driver_i2s for audio (added when that stub goes real).

# Board pin-map target (targets/). The application selects it with -DOMI_BOARD=<name>
# (mesh-node sets it explicitly). No default here: an unset board is a hard error, never a
# guessed pin map — a wrong pin on the wrong board is a silent hardware failure.
#
# The OMI_BOARD checks are guarded by NOT CMAKE_BUILD_EARLY_EXPANSION: ESP-IDF runs each
# component's CMakeLists twice — once in an early "requirements expansion" pass where project
# cache vars (incl. -DOMI_BOARD and mesh-node's set() default) are NOT visible, then again in
# the real configure. Without the guard the FATAL_ERROR fires during expansion and clean builds
# fail even with a valid board (incremental builds skip expansion, which is why it slipped by).
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    if(NOT OMI_BOARD)
        message(FATAL_ERROR "OMI_BOARD not set. The application must declare its hardware target, "
                            "e.g. -DOMI_BOARD=devkitc-digital | xiao-digital | devkitc-analog (see targets/).")
    endif()
    string(TOUPPER "${OMI_BOARD}" _omi_board_uc)
    string(REPLACE "-" "_" _omi_board_uc "${_omi_board_uc}")
    message(STATUS "OMI board target: ${OMI_BOARD} -> OMI_BOARD_${_omi_board_uc}")
endif()

idf_component_register(
    SRCS
        "clock_esptimer.c"
        "radio_espnow.c"
        "audio_i2s.c"
        "echo_noise_espsr.c"
        "bridge_in.c"
        "board_info.c"
    INCLUDE_DIRS "include" "${CMAKE_CURRENT_SOURCE_DIR}/../../targets"
    REQUIRES core esp_timer esp_wifi esp_driver_i2s esp_driver_gpio
)

# Define the selected board macro for the port sources (omi_board.h picks the pin map).
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE "OMI_BOARD_${_omi_board_uc}")
endif()
