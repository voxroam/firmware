idf_component_register(
    SRCS "app_main.c" "provisioning.c"
    INCLUDE_DIRS "."
    REQUIRES core esp32s3 esp_wifi esp_http_server nvs_flash esp_netif esp_event esp_timer
    EMBED_TXTFILES "portal.html"
)

# Synthetic multi-stream load sweep: `OMI_SYNTH_LOAD=1 idf.py build` compiles the k-ramp test
# harness (each board fakes k talkers to probe channel/RX-queue saturation without extra boards).
# Dormant in a normal build — the product firmware never includes it.
if(DEFINED ENV{OMI_SYNTH_LOAD})
    target_compile_definitions(${COMPONENT_LIB} PRIVATE OMI_SYNTH_LOAD)
    message(STATUS "OMI_SYNTH_LOAD set — building synthetic-load sweep firmware")
endif()
