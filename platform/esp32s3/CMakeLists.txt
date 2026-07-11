# ESP32-S3 platform port backends (implements the core's omi/ports.h).
#
# REQUIRES will grow as stubs become real: esp_wifi (ESP-NOW radio), esp_driver_i2s (audio),
# esp-sr (echo/noise). For now only esp_timer (real clock) + core (for ports.h) are needed.
idf_component_register(
    SRCS
        "clock_esptimer.c"
        "radio_espnow.c"
        "audio_i2s.c"
        "echo_noise_espsr.c"
    INCLUDE_DIRS "include"
    REQUIRES core esp_timer
)
