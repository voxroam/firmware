# ESP-IDF component registration for the portable core.
#
# The host build (firmware/host/CMakeLists.txt) compiles core/src directly and never reads
# this file, so the two builds don't conflict.
#
# opus_codec.c is not built on-target yet (needs a libopus managed component — added next).
# crypto.c uses the PSA Crypto API from ESP-IDF's bundled mbedtls.
idf_component_register(
    SRCS
        "src/voice_frame.c"
        "src/dedup.c"
        "src/jitter_buffer.c"
        "src/beacon.c"
        "src/timesync.c"
        "src/slotmap.c"
        "src/crypto.c"
    INCLUDE_DIRS "include"
    REQUIRES mbedtls
)
