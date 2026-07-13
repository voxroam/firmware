idf_component_register(
    SRCS "app_main.c"
    INCLUDE_DIRS "."
    REQUIRES bt nvs_flash esp_driver_i2s esp_driver_gpio esp_ringbuf esp_app_format
)
