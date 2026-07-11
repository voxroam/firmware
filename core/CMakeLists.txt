# ESP-IDF component registration for the portable core.
#
# The host build (firmware/host/CMakeLists.txt) compiles core/src directly and never reads
# this file, so the two builds don't conflict.
#
# opus_codec.c and crypto.c are intentionally NOT built on-target yet:
#   - opus_codec needs a libopus managed component (added with the I2S audio backend)
#   - crypto needs PSA config enabled in ESP-IDF's mbedtls (added next)
# The dependency-free framing + coordination modules build cleanly on-target now, which is
# what proves the core <-> IDF integration.
idf_component_register(
    SRCS
        "src/voice_frame.c"
        "src/dedup.c"
        "src/jitter_buffer.c"
        "src/beacon.c"
        "src/timesync.c"
        "src/slotmap.c"
    INCLUDE_DIRS "include"
)
