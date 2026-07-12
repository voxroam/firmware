idf_component_register(
    SRCS "app_main.c" "provisioning.c"
    INCLUDE_DIRS "."
    REQUIRES core esp32s3 esp_wifi esp_http_server nvs_flash esp_netif esp_event esp_timer
    EMBED_TXTFILES "portal.html"
)
