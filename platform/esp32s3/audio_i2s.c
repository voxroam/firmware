/*
 * Audio port — I2S mic capture + amp playback. STUB.
 *
 * To implement with the board: one full-duplex I2S0 channel at 16 kHz (INMP441 in on the
 * left slot, MAX98357A out) per wiring.md; capture/playback move int16 mono frames of
 * OMI_FRAME_SAMPLES. Verify on silicon: DMA buffer sizing vs. the 20 ms frame cadence and
 * real-time latency.
 */
#include "omi_port_esp32s3.h"

static int capture(void *ctx, int16_t *pcm, int frame_samples)
{
    (void)ctx;
    (void)pcm;
    (void)frame_samples;
    return -1;  /* TODO: i2s_channel_read */
}

static int playback(void *ctx, const int16_t *pcm, int frame_samples)
{
    (void)ctx;
    (void)pcm;
    (void)frame_samples;
    return -1;  /* TODO: i2s_channel_write */
}

omi_audio_port omi_esp32s3_audio(void)
{
    omi_audio_port p = { .ctx = NULL, .capture = capture, .playback = playback };
    return p;
}
