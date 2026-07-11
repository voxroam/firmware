/*
 * Echo/noise port — esp-sr AFE (AEC + NS + AGC). STUB.
 *
 * To implement with the board: feed the AFE the mic frame + the speaker reference frame, get
 * back the echo-cancelled mic. This is the least-portable port and can only be validated with
 * the real speaker/mic acoustic coupling in the shared shell — mandatory for full-duplex.
 */
#include "omi_port_esp32s3.h"

static void process(void *ctx, int16_t *mic, const int16_t *speaker_ref, int frame_samples)
{
    (void)ctx;
    (void)speaker_ref;
    (void)mic;
    (void)frame_samples;
    /* TODO: esp-sr AFE feed/fetch. Until then, mic passes through unmodified. */
}

omi_echo_noise_port omi_esp32s3_echo_noise(void)
{
    omi_echo_noise_port p = { .ctx = NULL, .process = process };
    return p;
}
