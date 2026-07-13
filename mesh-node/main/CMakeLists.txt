idf_component_register(
    SRCS "app_main.c" "provisioning.c"
    INCLUDE_DIRS "."
    REQUIRES core esp32s3 esp_wifi esp_http_server nvs_flash esp_netif esp_event esp_timer esp_app_format espressif__esp-sr
    EMBED_TXTFILES "portal.html"
)

# On-device esp-sr AEC/ERLE bench: `idf.py -DAEC_TEST=1 build`. Compiles the standalone AEC test
# (mesh-node/main/aec_test.c) + the portable echo simulator; runs instead of the mesh. Dormant
# in a normal build. Build product with -DAEC_TEST=0.
if(AEC_TEST)
    target_sources(${COMPONENT_LIB} PRIVATE
        "aec_test.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/aec/echo_sim.c")
    target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/aec")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE AEC_TEST)
    message(STATUS "AEC_TEST set — building on-device esp-sr AEC/ERLE bench")
endif()

# Synthetic multi-stream load sweep: `idf.py -DSYNTH_LOAD=1 build` compiles the k-ramp test
# harness (each board fakes k talkers to probe channel/RX-queue + decode/mix load without extra
# boards). Dormant in a normal build — the product firmware never includes it. A -D cache var
# (not an env var) so toggling it forces a CMake reconfigure; build product with -DSYNTH_LOAD=0.
if(SYNTH_LOAD)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE OMI_SYNTH_LOAD)
    message(STATUS "SYNTH_LOAD set — building synthetic-load sweep firmware")
endif()
