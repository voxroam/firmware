/*
 * End-to-end voice pipeline demo — host only, no ESP32.
 *
 *   input PCM ──► Opus encode ──► voice frame ──► lossy/reorder channel ──►
 *                dedup ──► jitter buffer ──► Opus decode / PLC conceal ──► output WAV
 *
 * Exercises the real core modules (opus_codec, voice_frame, dedup, jitter_buffer) against a
 * simulated ESP-NOW-like channel (unacked, lossy, mild reordering). Listen to the output to
 * judge concealment quality — the city-dropout lever — before any hardware exists.
 *
 *   pipeline_demo [input.wav] [output.wav]
 *
 * With no input, a 2 s 440 Hz tone is synthesized. Loss/reorder are deterministic (fixed seed)
 * so runs are reproducible.
 */
#include "omi/opus_codec.h"
#include "omi/voice_frame.h"
#include "omi/dedup.h"
#include "omi/jitter_buffer.h"
#include "omi/crypto.h"
#include "wav.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static const double LOSS_PROB    = 0.10;
static const double REORDER_PROB = 0.10;

/* One simulated sender, one boot — a fixed session id (a device picks a random one per boot). */
#define DEMO_SESSION 0x0001u

static uint32_t g_rng = 0x1234abcdu;

static uint32_t xrand(void)
{
    uint32_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    return x;
}

static int chance(double p)
{
    return ((double)(xrand() % 100000u) / 100000.0) < p;
}

typedef struct {
    uint32_t seq;
    uint8_t  wire[OMI_VOICE_MAX_WIRE];
    int      wire_len;
} packet_t;

/* One playout tick: pop the next frame and decode it, or conceal a gap. Sets *underrun
 * when the buffer has nothing playable (position not advanced). */
static void playout_one(omi_jitter_buffer *jb, omi_opus_decoder *dec, int16_t *out_pcm,
                        size_t *out_samples, size_t *played, size_t *concealed, int *underrun)
{
    uint8_t payload[OMI_VOICE_MAX_PAYLOAD];
    uint8_t plen = 0;
    omi_jb_status st = omi_jitter_pop(jb, payload, &plen);
    int16_t *dst = out_pcm + *out_samples;
    *underrun = 0;

    if (st == OMI_JB_OK) {
        if (omi_opus_decode(dec, payload, plen, dst) == OMI_FRAME_SAMPLES) {
            (*played)++;
            *out_samples += OMI_FRAME_SAMPLES;
        }
    } else if (st == OMI_JB_LOSS) {
        if (omi_opus_conceal(dec, dst) == OMI_FRAME_SAMPLES) {
            (*concealed)++;
            *out_samples += OMI_FRAME_SAMPLES;
        }
    } else {
        *underrun = 1;
    }
}

int main(int argc, char **argv)
{
    int16_t *in_pcm = NULL;
    size_t   in_samples = 0;
    uint32_t rate = OMI_SAMPLE_RATE_HZ;
    const char *out_path = (argc > 2) ? argv[2] : "pipeline_out.wav";

    if (argc > 1) {
        long n = omi_wav_read(argv[1], &in_pcm, &rate);
        if (n < 0) {
            fprintf(stderr, "error: cannot read %s as 16-bit mono PCM WAV (code %ld)\n", argv[1], n);
            return 1;
        }
        in_samples = (size_t)n;
        if (rate != OMI_SAMPLE_RATE_HZ) {
            fprintf(stderr, "error: input is %u Hz, expected %d Hz (no resampling)\n",
                    rate, OMI_SAMPLE_RATE_HZ);
            free(in_pcm);
            return 1;
        }
    } else {
        in_samples = (size_t)OMI_SAMPLE_RATE_HZ * 2;  /* 2 seconds */
        in_pcm = malloc(in_samples * sizeof(int16_t));
        if (in_pcm == NULL) {
            return 1;
        }
        for (size_t i = 0; i < in_samples; i++) {
            double t = (double)i / OMI_SAMPLE_RATE_HZ;
            in_pcm[i] = (int16_t)(8000.0 * sin(2.0 * M_PI * 440.0 * t));
        }
    }

    size_t num_frames = (in_samples + OMI_FRAME_SAMPLES - 1) / OMI_FRAME_SAMPLES;

    omi_opus_encoder *enc = omi_opus_encoder_create();
    omi_opus_decoder *dec = omi_opus_decoder_create();
    packet_t *pkts = calloc(num_frames, sizeof(packet_t));
    int16_t  *out_pcm = calloc(num_frames * OMI_FRAME_SAMPLES, sizeof(int16_t));
    if (enc == NULL || dec == NULL || pkts == NULL || out_pcm == NULL) {
        fprintf(stderr, "error: allocation/codec init failed\n");
        return 1;
    }

    omi_group group;
    if (omi_group_derive("open-mesh-demo", 14, &group) != 0) {
        fprintf(stderr, "error: group key derivation failed\n");
        return 1;
    }

    /* Encode, seal, and frame every 20 ms block (zero-pad the tail). Opus output is capped so
     * ciphertext + tag still fits the voice payload budget. */
    int16_t frame[OMI_FRAME_SAMPLES];
    for (size_t f = 0; f < num_frames; f++) {
        size_t off = f * OMI_FRAME_SAMPLES;
        size_t have = (off + OMI_FRAME_SAMPLES <= in_samples) ? OMI_FRAME_SAMPLES : (in_samples - off);
        memcpy(frame, in_pcm + off, have * sizeof(int16_t));
        if (have < OMI_FRAME_SAMPLES) {
            memset(frame + have, 0, (OMI_FRAME_SAMPLES - have) * sizeof(int16_t));
        }

        uint8_t opus[OMI_VOICE_MAX_PAYLOAD];
        int bytes = omi_opus_encode(enc, frame, opus, OMI_VOICE_MAX_PAYLOAD - OMI_AEAD_TAG_BYTES);
        if (bytes < 0) {
            fprintf(stderr, "error: encode failed at frame %zu\n", f);
            return 1;
        }

        uint8_t sealed[OMI_VOICE_MAX_PAYLOAD];
        int slen = omi_crypto_seal(&group, 1, DEMO_SESSION, (uint32_t)f, opus, (size_t)bytes,
                                   sealed, sizeof(sealed));
        if (slen < 0) {
            fprintf(stderr, "error: seal failed at frame %zu\n", f);
            return 1;
        }

        omi_voice_frame vf;
        memset(&vf, 0, sizeof(vf));
        vf.originator_id = 1;
        vf.sequence_num  = (uint32_t)f;
        vf.session       = DEMO_SESSION;
        vf.ttl           = 1;
        vf.payload_len   = (uint8_t)slen;
        memcpy(vf.payload, sealed, (size_t)slen);

        pkts[f].seq = (uint32_t)f;
        int w = omi_voice_frame_encode(&vf, pkts[f].wire, sizeof(pkts[f].wire));
        if (w < 0) {
            fprintf(stderr, "error: frame serialize failed at %zu\n", f);
            return 1;
        }
        pkts[f].wire_len = w;
    }

    /* Channel: mild reordering (swap adjacent), then per-packet loss. */
    for (size_t i = 0; i + 1 < num_frames; i++) {
        if (chance(REORDER_PROB)) {
            packet_t tmp = pkts[i];
            pkts[i] = pkts[i + 1];
            pkts[i + 1] = tmp;
        }
    }

    omi_dedup dedup;
    omi_dedup_init(&dedup);
    omi_jitter_buffer jb;
    omi_jitter_init(&jb);

    /* Interleave receive and playout: playout lags arrivals by START_DEPTH frames so the
     * jitter window slides forward with next_seq (push-all-then-drain would overflow it). */
    const size_t START_DEPTH = 4;
    size_t sent = num_frames, dropped = 0, duplicates = 0, auth_fail = 0;
    size_t played = 0, concealed = 0, out_samples = 0;

    for (size_t i = 0; i < num_frames; i++) {
        if (chance(LOSS_PROB)) {
            dropped++;
        } else {
            omi_voice_frame rx;
            if (omi_voice_frame_decode(pkts[i].wire, (size_t)pkts[i].wire_len, &rx) == 0) {
                uint8_t plain[OMI_VOICE_MAX_PAYLOAD];
                int plen = omi_crypto_open(&group, rx.originator_id, rx.session, rx.sequence_num,
                                           rx.payload, rx.payload_len, plain, sizeof(plain));
                if (plen < 0) {
                    auth_fail++;  /* dropped AND counted — never accepted unverified */
                } else if (omi_dedup_accept(&dedup, rx.originator_id, rx.session, rx.sequence_num)) {
                    omi_jitter_push(&jb, rx.sequence_num, plain, (uint8_t)plen);
                } else {
                    duplicates++;
                }
            }
        }
        if (i >= START_DEPTH) {
            int underrun;
            playout_one(&jb, dec, out_pcm, &out_samples, &played, &concealed, &underrun);
        }
    }

    /* Flush remaining buffered frames. */
    for (;;) {
        int underrun;
        playout_one(&jb, dec, out_pcm, &out_samples, &played, &concealed, &underrun);
        if (underrun) {
            break;
        }
    }

    int wr = omi_wav_write(out_path, out_pcm, out_samples, OMI_SAMPLE_RATE_HZ);
    if (wr != 0) {
        fprintf(stderr, "error: cannot write %s (code %d)\n", out_path, wr);
        return 1;
    }

    printf("pipeline: %zu frames (%zu ms of audio @ 20 ms/frame)\n", num_frames, num_frames * 20);
    printf("  channel : %zu sent, %zu dropped (%.0f%% loss), %zu duplicates\n",
           sent, dropped, 100.0 * (double)dropped / (double)sent, duplicates);
    printf("  crypto  : AES-CCM seal/open per frame, %zu auth failures\n", auth_fail);
    printf("  playout : %zu decoded, %zu concealed (PLC)\n", played, concealed);
    printf("  output  : %zu samples -> %s\n", out_samples, out_path);

    free(in_pcm);
    free(pkts);
    free(out_pcm);
    omi_opus_encoder_destroy(enc);
    omi_opus_decoder_destroy(dec);
    return 0;
}
