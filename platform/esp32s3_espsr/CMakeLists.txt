# Echo/noise backend: Espressif esp-sr bare AEC (esp_aec.h).
#
# A SEPARATE component on purpose. esp-sr is under the "ESPRESSIF MIT License", which grants
# permission only "for use on all ESPRESSIF SYSTEMS products" — a field-of-use limit that is
# GPLv3-incompatible (see ../../LICENSE-EXCEPTION.txt). Keeping it here, out of platform/esp32s3
# and out of core, means an `-DOMI_AEC=none` build never adds this directory, never resolves the
# esp-sr dependency, and produces an image with no esp-sr in it.
#
# The application opts in via mesh-node/CMakeLists.txt, which appends this directory to
# EXTRA_COMPONENT_DIRS and defines OMI_AEC_ESPSR.
idf_component_register(
    SRCS "echo_noise_espsr.c"
    REQUIRES core esp32s3
)
