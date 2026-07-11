/*
 * Echo/noise port — esp-sr AFE (AEC + NS + AGC). Intentional PASSTHROUGH for now.
 *
 * Unlike the radio and I2S backends, this is deliberately NOT written blind. Reasons:
 *   - Not needed for the first-flash radio test, nor for seq #1 (half-duplex PTT has no echo
 *     loop, so passthrough is correct there).
 *   - esp-sr's AFE uses a streaming feed()/fetch() model with its own chunk size and internal
 *     buffering — it does not map cleanly onto this synchronous per-frame process(), and the
 *     API is version-sensitive. Guessing the integration would be churn.
 *   - AEC is an ACOUSTIC function (speaker->mic coupling in the shared shell) — it can only be
 *     tuned/verified with the real hardware.
 *
 * Integration plan (do with the board): add the espressif/esp-sr managed component; build the
 * AFE with a mic+reference ("MR") input format; feed interleaved mic + speaker-reference
 * samples; fetch the echo-cancelled result. The reference channel is the frame handed to the
 * amp. Adapt the AFE chunk size to the 20 ms frame cadence (or buffer between them).
 *
 * Until then: passthrough (mic unchanged). Full-duplex open-mic will howl without real AEC —
 * that is expected, and is exactly why this port exists.
 */
#include "omi_port_esp32s3.h"

static void process(void *ctx, int16_t *mic, const int16_t *speaker_ref, int frame_samples)
{
    (void)ctx;
    (void)speaker_ref;
    (void)mic;
    (void)frame_samples;
    /* passthrough — see the AFE integration plan above */
}

omi_echo_noise_port omi_esp32s3_echo_noise(void)
{
    omi_echo_noise_port p = { .ctx = NULL, .process = process };
    return p;
}
