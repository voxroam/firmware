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
    /* Complexity 5, and this value is MEASURED, not inherited (docs/aec.md → The missing term).
     * On an ESP32-S3 @240 MHz / -O2, complexity 5 encodes a 20 ms frame in ~10.2 ms — half the
     * frame. That was affordable only once the esp-sr AEC (~7.7 ms) moved OFF the audio core into
     * its own task on core 0: inline, the two together needed ~22.5 ms per 20 ms frame, so the
     * loop ran at ~47.6 Hz and starved the I2S TX DMA, which repeats its last buffer when starved
     * — the audible "crackle". Complexity 0 (~5.6 ms) was the stopgap that proved the mechanism.
     * Do not raise this without re-reading the `diag:` line's enc= against the measured loop:
     * the ceiling is the 20 ms frame, not the encoder's own runtime. */
    opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(5));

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
