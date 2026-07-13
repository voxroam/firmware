# ESP32-S3 platform port backends (implements the core's omi/ports.h).
#
# esp_wifi provides ESP-NOW; esp_driver_i2s for audio (added when that stub goes real).

# Board pin-map target (targets/). The application selects it with -DOMI_BOARD=<name>
# (mesh-node sets it explicitly). No default here: an unset board is a hard error, never a
# guessed pin map — a wrong pin on the wrong board is a silent hardware failure.
if(NOT OMI_BOARD)
    message(FATAL_ERROR "OMI_BOARD not set. The application must declare its hardware target, "
                        "e.g. -DOMI_BOARD=devkitc-digital | xiao-digital | devkitc-analog (see targets/).")
endif()
string(TOUPPER "${OMI_BOARD}" _omi_board_uc)
string(REPLACE "-" "_" _omi_board_uc "${_omi_board_uc}")
message(STATUS "OMI board target: ${OMI_BOARD} -> OMI_BOARD_${_omi_board_uc}")

idf_component_register(
    SRCS
        "clock_esptimer.c"
        "radio_espnow.c"
        "audio_i2s.c"
        "echo_noise_espsr.c"
    INCLUDE_DIRS "include" "${CMAKE_CURRENT_SOURCE_DIR}/../../targets"
    REQUIRES core esp_timer esp_wifi esp_driver_i2s esp_driver_gpio
)

# Define the selected board macro for the port sources (omi_board.h picks the pin map).
target_compile_definitions(${COMPONENT_LIB} PRIVATE "OMI_BOARD_${_omi_board_uc}")
