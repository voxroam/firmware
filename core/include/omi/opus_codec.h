/*
 * Opus codec wrapper for the voice path.
 *
 * Config (locked in the project docs): 16 kHz mono, 20 ms frames (320 samples), ~16 kbps.
 * Opus is portable (BSD) — the same API on host (system libopus) and on ESP32 (arduino-libopus),
 * so this lives in core/, not in a platform port.
 *
 * Packet-loss concealment uses Opus's own PLC (decode with a NULL packet) rather than a
 * hand-rolled concealer — it reconstructs a plausible frame from decoder state.
 */
#ifndef OMI_OPUS_CODEC_H
#define OMI_OPUS_CODEC_H

#include <stdint.h>
#include <stddef.h>

#define OMI_SAMPLE_RATE_HZ 16000
#define OMI_FRAME_MS       20
#define OMI_FRAME_SAMPLES  ((OMI_SAMPLE_RATE_HZ / 1000) * OMI_FRAME_MS)  /* 320 */
#define OMI_TARGET_BITRATE 16000

typedef struct omi_opus_encoder omi_opus_encoder;
typedef struct omi_opus_decoder omi_opus_decoder;

/* The encoder complexity this image was BUILT with (override: -DOPUS_COMPLEXITY=N). Report it at
 * boot: a board must state its own setting rather than rely on anyone remembering what was
 * flashed onto which unit — that is how the 2026-07-15 complexity A/B was invalidated. */
int omi_opus_encoder_complexity(void);

omi_opus_encoder *omi_opus_encoder_create(void);
void omi_opus_encoder_destroy(omi_opus_encoder *e);

/* Encode one OMI_FRAME_SAMPLES mono frame. Returns bytes written (>0), <0 on error. */
int omi_opus_encode(omi_opus_encoder *e, const int16_t *pcm, uint8_t *out, size_t out_cap);

omi_opus_decoder *omi_opus_decoder_create(void);
void omi_opus_decoder_destroy(omi_opus_decoder *d);

/* Reset decoder state (Opus OPUS_RESET_STATE) — used when a mixer talker slot is reclaimed and
 * reassigned, so the new stream does not inherit the previous talker's PLC history. */
void omi_opus_decoder_reset(omi_opus_decoder *d);

/* Decode one packet into OMI_FRAME_SAMPLES samples. Returns samples (>0), <0 on error. */
int omi_opus_decode(omi_opus_decoder *d, const uint8_t *in, size_t len, int16_t *pcm);

/* Conceal one lost packet (Opus built-in PLC). Returns samples (>0), <0 on error.
 * Advances decoder state exactly as a real decode would — must be called in playout order. */
int omi_opus_conceal(omi_opus_decoder *d, int16_t *pcm);

#endif /* OMI_OPUS_CODEC_H */
