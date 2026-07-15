# ESP-IDF component registration for the portable core.
#
# The host build (firmware/host/CMakeLists.txt) compiles core/src directly and never reads
# this file, so the two builds don't conflict.
#
# crypto.c uses PSA Crypto (bundled mbedtls); opus_codec.c uses the esp-libopus managed
# component (see idf_component.yml).
idf_component_register(
    SRCS
        "src/voice_frame.c"
        "src/dedup.c"
        "src/jitter_buffer.c"
        "src/beacon.c"
        "src/timesync.c"
        "src/slotmap.c"
        "src/crypto.c"
        "src/opus_codec.c"
        "src/mixer.c"
        "src/link_stats.c"
    INCLUDE_DIRS "include"
    REQUIRES mbedtls
)

# Opus encoder complexity: `idf.py -DOPUS_COMPLEXITY=5 build`. Default 0 (see opus_codec.c for
# why: the 8-node frame budget, measured). A cache var, so toggling it forces a reconfigure —
# and the node logs the value at boot, so no A/B depends on remembering which unit got which.
if(DEFINED OPUS_COMPLEXITY)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE OMI_OPUS_COMPLEXITY=${OPUS_COMPLEXITY})
    message(STATUS "OPUS_COMPLEXITY=${OPUS_COMPLEXITY} — non-default Opus encoder complexity")
endif()
