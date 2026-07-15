/*
 * Multi-talker mixer.
 *
 * A 2-8 node mesh is many-to-many: a node hears several concurrent talkers and must play them
 * together. Each remote originator gets its OWN jitter buffer and its OWN Opus decoder — the
 * decoder is stateful (PLC reconstructs from prior frames), so streams cannot share one. Every
 * playout tick pops one frame per active talker (decode, or conceal on a gap), sums them, and
 * soft-limits the mix to one output frame.
 *
 * A talker slot is claimed on first sight of an originator and reclaimed after a run of
 * underruns (the talker went silent / left) — membership self-heal at the audio layer. A full
 * table rejects a further originator explicitly (returns false), never silently drops one into
 * an occupied slot.
 *
 * Replaces the single jitter buffer + single decoder that only served the 2-node case.
 */
#ifndef OMI_MIXER_H
#define OMI_MIXER_H

#include "omi/opus_codec.h"    /* OMI_FRAME_SAMPLES */
#include "omi/jitter_buffer.h"
#include <stdint.h>
#include <stdbool.h>

#define OMI_MIXER_MAX_TALKERS 8      /* one per node in the 2-8 scope (a node hears up to 7 others) */
#define OMI_MIXER_START_DEPTH 3      /* per-talker priming: ~60 ms cushion before it plays out */
#define OMI_MIXER_IDLE_RECLAIM 50    /* consecutive underrun ticks (~1 s) before a slot is freed */

typedef struct {
    bool              used;
    uint8_t           uid;
    uint16_t          session;       /* sender's per-boot id; a change re-primes this slot */
    bool              started;       /* reached START_DEPTH → contributing to the mix */
    size_t            pushes;        /* frames buffered before priming completes */
    uint16_t          idle_ticks;    /* consecutive underruns → reclaim when past IDLE_RECLAIM */
    omi_jitter_buffer jb;
    omi_opus_decoder *dec;
} omi_mixer_talker;

typedef struct {
    omi_mixer_talker talker[OMI_MIXER_MAX_TALKERS];
} omi_mixer;

/* Allocate the mixer and its per-talker Opus decoders. Returns NULL on allocation failure
 * (never a partially-built mixer). Large — heap only, not a stack object. */
omi_mixer *omi_mixer_create(void);
void omi_mixer_destroy(omi_mixer *m);

/* Route a decrypted voice payload to its originator's jitter buffer, claiming a talker slot on
 * first sight. Returns true if buffered; false if the frame was rejected (buffer full/stale) or
 * the talker table is full (no free slot — reported, not silently merged).
 *
 * `session` is the sender's per-boot id (omi/voice_frame.h). A changed session re-primes the
 * slot: the jitter buffer has locked its playout position to the OLD seq run, so a rebooted
 * sender's restarted seq would otherwise be rejected as already-played — muting a talker that
 * dedup had already correctly re-admitted. The decoder is reset with it (its PLC state belongs
 * to the old stream). */
bool omi_mixer_push(omi_mixer *m, uint8_t originator, uint16_t session, uint32_t seq,
                    const uint8_t *payload, uint8_t len);

/* Produce one mixed OMI_FRAME_SAMPLES frame: pop+decode (or conceal) each started talker, sum,
 * soft-limit into out. Reclaims talkers idle past OMI_MIXER_IDLE_RECLAIM. Returns the number of
 * talkers that contributed audio this tick (0 → out is silence). `decodes`/`conceals`, if
 * non-NULL, receive the per-tick decode and conceal counts (for CPU-load measurement). */
int omi_mixer_tick(omi_mixer *m, int16_t *out, unsigned *decodes, unsigned *conceals);

/* Number of currently claimed talker slots (for stats). */
int omi_mixer_active(const omi_mixer *m);

#endif /* OMI_MIXER_H */
