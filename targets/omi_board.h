/*
 * Board pin-map selector — the ELRS-style target layer.
 *
 * Exactly one OMI_BOARD_* macro must be defined by the build (see
 * platform/esp32s3/CMakeLists.txt, which derives it from -DOMI_BOARD=<name>). Each board
 * header defines the same OMI_PIN_* / OMI_AUDIO_FRONTEND_* / OMI_LED_* names for a specific
 * board so the platform backends carry no hard-coded pins.
 *
 * No fallback: an unset or unknown board is a hard #error here, never a guessed pin map — a
 * wrong pin on the wrong board is a silent hardware failure, exactly what the project's
 * no-silent-default rule exists to prevent.
 *
 * The GPIO_NUM_* values resolve against the ESP-IDF gpio header, which the consuming platform
 * backend (platform/esp32s3/) includes before this file.
 */
#ifndef OMI_BOARD_H
#define OMI_BOARD_H

#if defined(OMI_BOARD_DEVKITC_DIGITAL)
#  include "board_devkitc_digital.h"
#elif defined(OMI_BOARD_XIAO_DIGITAL)
#  include "board_xiao_digital.h"
#elif defined(OMI_BOARD_DEVKITC_ANALOG)
#  include "board_devkitc_analog.h"
#else
#  error "No OMI_BOARD_* target selected. Build with -DOMI_BOARD=devkitc-digital | xiao-digital | devkitc-analog. There is no default pin map."
#endif

#endif /* OMI_BOARD_H */
