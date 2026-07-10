/*
 * Open Mesh Intercom — platform port interfaces (the HAL boundary).
 *
 * The portable `core/` depends ONLY on these interfaces, never on a vendor SDK.
 * Each port is a small vtable (struct of function pointers) that a platform backend
 * fills in:
 *
 *   - host builds  → sim radio, WAV audio, passthrough echo/noise, wall-clock timer
 *                    (for tests and pre-hardware development on a laptop)
 *   - ESP32-S3     → ESP-NOW radio, I2S audio, esp-sr echo/noise, esp_timer clock
 *
 * Swapping SoC reimplements these backends, not the core. Two of them (echo/noise and
 * clock) are the substantial per-platform ports called out in the project docs.
 *
 * No fallbacks: a backend that cannot perform an operation returns a negative error,
 * it does not silently substitute a default.
 */
#ifndef OMI_PORTS_H
#define OMI_PORTS_H

#include <stdint.h>
#include <stddef.h>

/* Broadcast datagram transport (ESP-NOW on device; in-memory channel on host).
 * Broadcasts are unacknowledged and never retransmitted — matches ESP-NOW semantics. */
typedef struct {
    void *ctx;
    /* Send one broadcast datagram. Returns 0 on success, <0 on error. */
    int (*broadcast)(void *ctx, const uint8_t *data, size_t len);
    /* Copy the next received datagram into buf. Returns length (>0), 0 if none, <0 error. */
    int (*receive)(void *ctx, uint8_t *buf, size_t buf_cap);
} omi_radio_port;

/* PCM audio capture + playback (I2S on device; WAV files on host).
 * Mono int16 samples at the configured rate (16 kHz for the voice path). */
typedef struct {
    void *ctx;
    /* Read frame_samples of mono int16 PCM. Returns samples read (<0 on error). */
    int (*capture)(void *ctx, int16_t *pcm, int frame_samples);
    /* Write frame_samples of mono int16 PCM for playback. Returns samples written (<0 error). */
    int (*playback)(void *ctx, const int16_t *pcm, int frame_samples);
} omi_audio_port;

/* Echo cancellation + noise suppression + AGC (esp-sr on device; passthrough/mock on host).
 * Processes one mic frame in place, given the concurrent speaker reference frame.
 * Mandatory on device: speaker + mic share one shell → feedback without it. */
typedef struct {
    void *ctx;
    void (*process)(void *ctx, int16_t *mic, const int16_t *speaker_ref, int frame_samples);
} omi_echo_noise_port;

/* Monotonic microsecond clock (esp_timer on device; wall clock on host).
 * Basis for TDMA slot timing later. */
typedef struct {
    void *ctx;
    uint64_t (*now_us)(void *ctx);
} omi_clock_port;

#endif /* OMI_PORTS_H */
