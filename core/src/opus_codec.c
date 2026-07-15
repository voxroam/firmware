#include "omi/opus_codec.h"

#include <opus.h>
#include <stdlib.h>

struct omi_opus_encoder { OpusEncoder *enc; };
struct omi_opus_decoder { OpusDecoder *dec; };

omi_opus_encoder *omi_opus_encoder_create(void)
{
    int err = OPUS_OK;
    OpusEncoder *enc = opus_encoder_create(OMI_SAMPLE_RATE_HZ, 1, OPUS_APPLICATION_VOIP, &err);
    if (err != OPUS_OK || enc == NULL) {
        return NULL;
    }
    opus_encoder_ctl(enc, OPUS_SET_BITRATE(OMI_TARGET_BITRATE));
    /* BENCH EXPERIMENT 2026-07-15 — complexity 0, was 5. MEASURED on an S3: complexity 5 encodes
     * a 20 ms frame in ~10.2 ms. The old comment here claimed "well under 20 ms", which was true
     * of encode ALONE and false of the real loop: alongside the esp-sr AEC (~7.7 ms) the audio
     * task needs ~22.5 ms per 20 ms frame, so it runs at ~47.6 Hz and starves the I2S TX DMA
     * ~2.4x/s. The DMA repeats its last buffer when starved — audible clicks, generated in
     * hardware downstream of every buffer the firmware can capture (which is why recorded WAVs
     * looked clean while the speaker crackled). Encode cost was never measured until now.
     * Tune UP to the highest complexity that keeps the measured loop under 20 ms — see the
     * `diag:` line's enc= field. This is a measurement to be redone, not a magic number. */
    opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(0));

    omi_opus_encoder *e = calloc(1, sizeof(*e));
    if (e == NULL) {
        opus_encoder_destroy(enc);
        return NULL;
    }
    e->enc = enc;
    return e;
}

void omi_opus_encoder_destroy(omi_opus_encoder *e)
{
    if (e == NULL) {
        return;
    }
    opus_encoder_destroy(e->enc);
    free(e);
}

int omi_opus_encode(omi_opus_encoder *e, const int16_t *pcm, uint8_t *out, size_t out_cap)
{
    if (e == NULL || pcm == NULL || out == NULL) {
        return -1;
    }
    opus_int32 n = opus_encode(e->enc, pcm, OMI_FRAME_SAMPLES, out, (opus_int32)out_cap);
    if (n < 0) {
        return -2;
    }
    return (int)n;
}

omi_opus_decoder *omi_opus_decoder_create(void)
{
    int err = OPUS_OK;
    OpusDecoder *dec = opus_decoder_create(OMI_SAMPLE_RATE_HZ, 1, &err);
    if (err != OPUS_OK || dec == NULL) {
        return NULL;
    }
    omi_opus_decoder *d = calloc(1, sizeof(*d));
    if (d == NULL) {
        opus_decoder_destroy(dec);
        return NULL;
    }
    d->dec = dec;
    return d;
}

void omi_opus_decoder_destroy(omi_opus_decoder *d)
{
    if (d == NULL) {
        return;
    }
    opus_decoder_destroy(d->dec);
    free(d);
}

void omi_opus_decoder_reset(omi_opus_decoder *d)
{
    if (d == NULL) {
        return;
    }
    opus_decoder_ctl(d->dec, OPUS_RESET_STATE);
}

int omi_opus_decode(omi_opus_decoder *d, const uint8_t *in, size_t len, int16_t *pcm)
{
    if (d == NULL || in == NULL || pcm == NULL) {
        return -1;
    }
    int n = opus_decode(d->dec, in, (opus_int32)len, pcm, OMI_FRAME_SAMPLES, 0);
    if (n < 0) {
        return -2;
    }
    return n;
}

int omi_opus_conceal(omi_opus_decoder *d, int16_t *pcm)
{
    if (d == NULL || pcm == NULL) {
        return -1;
    }
    int n = opus_decode(d->dec, NULL, 0, pcm, OMI_FRAME_SAMPLES, 0);
    if (n < 0) {
        return -2;
    }
    return n;
}
