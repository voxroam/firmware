/*
 * Echo/noise port — null backend. No echo cancellation.
 *
 * Selected by `-DOMI_AEC=none`. This is a DECLARED CONFIGURATION, not a fallback: the mic frame
 * is passed through untouched and no esp-sr code is linked into the image.
 *
 * When it is correct:
 *   - push-to-talk / half-duplex — the loop never opens, so there is no echo to cancel;
 *   - physically separated microphone and speaker (a car install, an open-face helmet with
 *     earbuds) — the acoustic path is too weak to matter;
 *   - you are supplying your own canceller behind this port.
 *
 * When it is WRONG: full-duplex open-mic with speaker and mic in one helmet shell — the default
 * configuration. That WILL feed back. app_main logs a loud banner at boot; it does not stop you,
 * because "no AEC" is a legitimate choice for the cases above and the firmware must not guess
 * which one you are in.
 *
 * Licensing: this backend links nothing beyond the core, so an `OMI_AEC=none` image needs no
 * section 7 additional permission (see ../../LICENSE-EXCEPTION.txt).
 */
#include "omi_port_esp32s3.h"

static void process(void *ctx, int16_t *mic, const int16_t *speaker_ref, int frame_samples)
{
    (void)ctx; (void)mic; (void)speaker_ref; (void)frame_samples;
    /* Deliberately nothing: the mic frame is already what the caller wants passed on. */
}

omi_echo_noise_port omi_esp32s3_echo_noise_null(void)
{
    omi_echo_noise_port p = { .ctx = NULL, .process = process };
    return p;
}
