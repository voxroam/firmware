idf_component_register(
    SRCS "app_main.c"
    INCLUDE_DIRS "."
    REQUIRES bt nvs_flash esp_driver_i2s esp_driver_gpio esp_ringbuf esp_app_format esp_driver_uart vfs
)

# Bisection tap: `idf.py -DCLASSIC_TAP=1 build` streams the classic's OWN resampled audio (before
# the I2S bridge) as 8 kHz µ-law over UART, so record-wav.py + Whisper can check whether corruption
# is in the classic (A2DP/resample) or introduced by the bridge. Build product with -DCLASSIC_TAP=0.
if(CLASSIC_TAP)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CLASSIC_TAP)
    message(STATUS "CLASSIC_TAP set — streaming classic resampled audio over UART")
endif()

# I2S bridge diagnostic: `idf.py -DCLASSIC_TESTGEN=1 build` sends a known 16-bit ramp over the I2S
# bridge with no Bluetooth, so the S3 capture reveals the exact framing transform. Product: =0.
if(CLASSIC_TESTGEN)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CLASSIC_TESTGEN)
    message(STATUS "CLASSIC_TESTGEN set — I2S ramp generator (no BT)")
endif()
