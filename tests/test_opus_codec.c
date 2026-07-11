#include "omi/opus_codec.h"
#include "omi/voice_frame.h"
#include "check.h"
#include <math.h>

/* Fill one frame with a 440 Hz sine so encode/decode has real signal energy. */
static void make_tone(int16_t *pcm, int start_sample)
{
    for (int i = 0; i < OMI_FRAME_SAMPLES; i++) {
        double t = (double)(start_sample + i) / OMI_SAMPLE_RATE_HZ;
        pcm[i] = (int16_t)(8000.0 * sin(2.0 * M_PI * 440.0 * t));
    }
}

static long frame_energy(const int16_t *pcm)
{
    long e = 0;
    for (int i = 0; i < OMI_FRAME_SAMPLES; i++) {
        e += (long)pcm[i] * pcm[i];
    }
    return e;
}

int main(void)
{
    omi_opus_encoder *enc = omi_opus_encoder_create();
    omi_opus_decoder *dec = omi_opus_decoder_create();
    CHECK(enc != NULL);
    CHECK(dec != NULL);
    if (enc == NULL || dec == NULL) {
        return TEST_RESULT();
    }

    int16_t pcm[OMI_FRAME_SAMPLES];
    uint8_t packet[OMI_VOICE_MAX_PAYLOAD];
    int16_t out[OMI_FRAME_SAMPLES];

    /* Encode a few frames; sizes stay within the voice payload budget. */
    for (int f = 0; f < 5; f++) {
        make_tone(pcm, f * OMI_FRAME_SAMPLES);
        int bytes = omi_opus_encode(enc, pcm, packet, sizeof(packet));
        CHECK(bytes > 0);
        CHECK(bytes <= (int)OMI_VOICE_MAX_PAYLOAD);

        int samples = omi_opus_decode(dec, packet, (size_t)bytes, out);
        CHECK(samples == OMI_FRAME_SAMPLES);
    }

    /* After warmup, PLC should synthesize a full non-silent frame for a lost packet. */
    int concealed = omi_opus_conceal(dec, out);
    CHECK(concealed == OMI_FRAME_SAMPLES);
    CHECK(frame_energy(out) > 0);

    omi_opus_encoder_destroy(enc);
    omi_opus_decoder_destroy(dec);
    return TEST_RESULT();
}
