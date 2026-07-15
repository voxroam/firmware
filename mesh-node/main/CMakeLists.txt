idf_component_register(
    SRCS "app_main.c" "provisioning.c"
    INCLUDE_DIRS "."
    REQUIRES core esp32s3 esp_wifi esp_http_server nvs_flash esp_netif esp_event esp_timer esp_app_format esp_driver_uart vfs
    EMBED_TXTFILES "portal.html"
)

# On-device esp-sr AEC/ERLE bench: `idf.py -DAEC_TEST=1 build`. Compiles the standalone AEC test
# (mesh-node/main/aec_test.c) + the portable echo simulator; runs instead of the mesh. Dormant
# in a normal build. Build product with -DAEC_TEST=0.
if(AEC_TEST)
    if(NOT OMI_AEC STREQUAL "espsr")
        message(FATAL_ERROR "AEC_TEST benches the esp-sr canceller; it requires -DOMI_AEC=espsr.")
    endif()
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

# Speaker bring-up: `idf.py -DTONE_TEST=1 build` plays an alternating tone out the amp/speaker
# instead of running the mesh — proves the DOUT->amp->speaker output path on a lone board (playout
# otherwise sources only received frames). Dormant in a normal build. Build product with -DTONE_TEST=0.
if(TONE_TEST)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TONE_TEST)
    message(STATUS "TONE_TEST set — building speaker tone bring-up firmware")
endif()

# Objective speaker measurement: `idf.py -DTONE_CAP=1 build` plays a sweep while capturing the
# board's own mic into PSRAM, then base64-dumps it over serial for host-side THD analysis (also the
# AEC acoustic-loopback rig). Dormant in a normal build. Build product with -DTONE_CAP=0.
if(TONE_CAP)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TONE_CAP)
    message(STATUS "TONE_CAP set — building speaker capture/measurement firmware")
endif()

# Consumer-link bridge capture: `idf.py -DBRIDGE_CAP=1 build` records the I2S1 bridge input (phone
# audio from the classic ESP32) to PSRAM and base64-dumps it — localizes phone-audio distortion
# (upstream vs S3 output). Dormant in a normal build. Build product with -DBRIDGE_CAP=0.
if(BRIDGE_CAP)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BRIDGE_CAP)
    message(STATUS "BRIDGE_CAP set — building bridge-input capture firmware")
endif()

# Mesh playout capture: `idf.py -DMESH_CAP=1 build` runs the NORMAL mesh voice pipeline and, once
# decoded voice appears, records 10 s of BOTH the raw mixer output (pre-gain) and the final
# post-limiter playout (exactly what I2S gets) to PSRAM, then base64-dumps both — localizes
# crackle: gaps/discontinuities in the dump = radio/concealment; clean dump but crackling
# speaker = analog (amp rail sag). Dormant in a normal build. Build product with -DMESH_CAP=0.
if(MESH_CAP)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE MESH_CAP)
    message(STATUS "MESH_CAP set — building mesh-playout capture firmware")
endif()

# Bridge input stream: `idf.py -DBRIDGE_STREAM=1 build` streams the bridge (phone) audio as 8 kHz
# µ-law over UART (voicelink-demo wire format) so tools/record-wav.py captures any length for
# Whisper. Dormant in a normal build. Build product with -DBRIDGE_STREAM=0.
if(BRIDGE_STREAM)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BRIDGE_STREAM)
    message(STATUS "BRIDGE_STREAM set — building bridge-input µ-law stream firmware")
endif()
