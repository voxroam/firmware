#
# Host build for the portable core — runs on a laptop, no ESP32 required.
#
# This is deliberately SEPARATE from the eventual ESP-IDF device build (which will wrap
# ../core as an IDF component under ../mesh-node). The same core/ sources feed both; only
# the platform/ backends differ.
#
#   cmake -S firmware/host -B firmware/host/build -G Ninja
#   cmake --build firmware/host/build
#   ctest --test-dir firmware/host/build --output-on-failure
#   ./firmware/host/build/pipeline_demo [in.wav] [out.wav]
#
cmake_minimum_required(VERSION 3.20)
project(omi_host C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

enable_testing()

find_package(PkgConfig REQUIRED)
pkg_check_modules(OPUS REQUIRED IMPORTED_TARGET opus)
pkg_check_modules(MBEDCRYPTO REQUIRED IMPORTED_TARGET mbedcrypto)  # PSA Crypto (mbedTLS 4.x)

set(CORE_DIR  ${CMAKE_CURRENT_SOURCE_DIR}/../core)
set(TESTS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../tests)

add_library(omi_core STATIC
    ${CORE_DIR}/src/voice_frame.c
    ${CORE_DIR}/src/dedup.c
    ${CORE_DIR}/src/jitter_buffer.c
    ${CORE_DIR}/src/opus_codec.c
    ${CORE_DIR}/src/crypto.c
    ${CORE_DIR}/src/beacon.c
    ${CORE_DIR}/src/timesync.c
    ${CORE_DIR}/src/slotmap.c
    ${CORE_DIR}/src/mixer.c
    ${CORE_DIR}/src/link_stats.c
)
target_include_directories(omi_core PUBLIC ${CORE_DIR}/include)
target_link_libraries(omi_core PUBLIC PkgConfig::OPUS PkgConfig::MBEDCRYPTO)
target_compile_options(omi_core PRIVATE -Wall -Wextra -Werror)
# Match the device: -DOPUS_COMPLEXITY=N overrides the encoder complexity (default 0 in opus_codec.c).
if(DEFINED OPUS_COMPLEXITY)
    target_compile_definitions(omi_core PUBLIC OMI_OPUS_COMPLEXITY=${OPUS_COMPLEXITY})
endif()

# Unit tests — each returns non-zero on failure.
set(OMI_TESTS voice_frame dedup jitter_buffer opus_codec crypto timesync slotmap election mixer link_stats)
foreach(t ${OMI_TESTS})
    add_executable(test_${t} ${TESTS_DIR}/test_${t}.c)
    target_link_libraries(test_${t} PRIVATE omi_core)
    target_include_directories(test_${t} PRIVATE ${TESTS_DIR})
    target_compile_options(test_${t} PRIVATE -Wall -Wextra -Werror)
    add_test(NAME ${t} COMMAND test_${t})
endforeach()
target_link_libraries(test_opus_codec PRIVATE m)  # sin() in the tone generator
target_link_libraries(test_mixer PRIVATE m)       # sin() in the tone generator

# End-to-end pipeline demo (host-only WAV + channel sim + core pipeline).
add_executable(pipeline_demo
    ${CMAKE_CURRENT_SOURCE_DIR}/pipeline_demo.c
    ${CMAKE_CURRENT_SOURCE_DIR}/wav.c
)
target_include_directories(pipeline_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(pipeline_demo PRIVATE omi_core m)
target_compile_options(pipeline_demo PRIVATE -Wall -Wextra -Werror)

# Multi-node mesh simulator — clock sync. Also a regression check (exits non-zero if the
# residual sync error exceeds the bound).
add_executable(mesh_sim ${CMAKE_CURRENT_SOURCE_DIR}/mesh_sim.c)
target_link_libraries(mesh_sim PRIVATE omi_core)
target_compile_options(mesh_sim PRIVATE -Wall -Wextra -Werror)
add_test(NAME mesh_sim COMMAND mesh_sim)

# Acoustic-echo simulator demo — adds a software echo to a recording (portable echo_sim, shared
# with the on-device AEC test). Lets a human hear the simulated echo before a speaker exists.
add_executable(aec_echo_demo
    ${CMAKE_CURRENT_SOURCE_DIR}/aec_echo_demo.c
    ${CMAKE_CURRENT_SOURCE_DIR}/wav.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../tools/aec/echo_sim.c
)
target_include_directories(aec_echo_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(aec_echo_demo PRIVATE m)
target_compile_options(aec_echo_demo PRIVATE -Wall -Wextra -Werror)

# echo_sim unit test (delay + energy sanity).
add_executable(test_echo_sim ${TESTS_DIR}/test_echo_sim.c ${CMAKE_CURRENT_SOURCE_DIR}/../tools/aec/echo_sim.c)
target_include_directories(test_echo_sim PRIVATE ${TESTS_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../tools/aec)
target_link_libraries(test_echo_sim PRIVATE m)
target_compile_options(test_echo_sim PRIVATE -Wall -Wextra -Werror)
add_test(NAME echo_sim COMMAND test_echo_sim)
