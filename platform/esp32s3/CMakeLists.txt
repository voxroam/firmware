# ESP32-S3 platform port backends (implements the core's omi/ports.h).
#
# esp_wifi provides ESP-NOW; esp_driver_i2s for audio (added when that stub goes real).
idf_component_register(
    SRCS
        "clock_esptimer.c"
        "radio_espnow.c"
        "audio_i2s.c"
        "echo_noise_espsr.c"
    INCLUDE_DIRS "include"
    REQUIRES core esp_timer esp_wifi esp_driver_i2s esp_driver_gpio
)
