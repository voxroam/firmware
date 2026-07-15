#include "omi/opus_codec.h"

#include <opus.h>
#include <stdlib.h>

/* Encoder complexity. Default 0 (~5.6 ms/frame on an S3 @240 MHz, -O2) — a MEASURED value, not
 * an inherited one (docs/aec.md → The missing term).
 *
 * THE DEFAULT IS NOT THE PREFERRED SOUND. A blind A/B (2026-07-16, controlled source: one podcast
 * played into each talker's mic in turn, so identical content through both encoders; listener
 * judged before knowing which unit was which) found **complexity 5 audibly better**, and
 * complexity 0 "rather sharp to the ear". Complexity 5 (~11.8 ms) fits at 1 talker now that the
 * esp-sr AEC runs on core 0 — but leaves only ~3 ms of slack, and the 8-node target (7 decoded
 * talkers, ~8.6 ms of mixer) does not fit in it. 2-8 nodes is a locked project constraint and
 * audio quality is not, so the scope wins by default. Running 5 is a deliberate trade down to
 * 2-4 nodes, not a free upgrade.
 *
 * The trade may be escapable: moving the mixer/decode to core 0 (as the AEC already is) would
 * free ~8.6 ms on core 1 ⇒ ~17 ms at 7 talkers, i.e. complexity 5 AND 8 nodes. Core 0 would then
 * carry AEC ~9 + mix ~8.6 + Wi-Fi, which is tight — measure it (`-DSYNTH_LOAD=1`, k=7), do not
 * reason about it. Until that measurement exists this default stands.
 *
 * Override per build: `idf.py -DOPUS_COMPLEXITY=5 build` (see core/CMakeLists.txt). The value is
 * logged at boot by mesh-node, so a board always states its own setting rather than relying on
 * anyone's memory of what was flashed — an A/B on 2026-07-15 was invalidated exactly that way.
 * The ceiling is the 20 ms FRAME, not the encoder's runtime: re-check `enc=` in the `diag:` line
 * against the measured loop rate before raising it. */
#ifndef OMI_OPUS_COMPLEXITY
#define OMI_OPUS_COMPLEXITY 0
#endif
#if OMI_OPUS_COMPLEXITY < 0 || OMI_OPUS_COMPLEXITY > 10
#error "OMI_OPUS_COMPLEXITY must be 0..10"
#endif

int omi_opus_encoder_complexity(void)
{
    return OMI_OPUS_COMPLEXITY;
}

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
    opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(OMI_OPUS_COMPLEXITY));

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
