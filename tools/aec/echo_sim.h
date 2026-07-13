/*
 * Acoustic echo simulator — software stand-in for the speaker->mic coupling, so the AEC can be
 * developed and its convergence measured BEFORE a physical speaker exists.
 *
 * Models the echo path as: bulk delay (speaker + DMA latency) -> a synthetic room/enclosure
 * impulse response (dense, exponentially decaying) -> a soft-saturating nonlinearity (cheap
 * speaker/Class-D amp distortion). Given the far-end reference frame (what would drive the
 * speaker), it produces the echo that would appear in the mic; the caller adds it to the
 * near-end signal to form the simulated mic input.
 *
 * HONEST LIMITS (see firmware/docs/aec.md): this reproduces a *linear path plus a memoryless
 * nonlinearity*. It does NOT reproduce the real enclosure's true impulse response, its
 * resonances, or structural (vibration) coupling — those are unknown until measured in the
 * actual shell. A green result here means the AEC is wired correctly and cancels a plausible
 * echo; it is not sign-off for the helmet. Portable C (host + ESP32), no vendor SDK.
 */
#ifndef OMI_ECHO_SIM_H
#define OMI_ECHO_SIM_H

#include <stdint.h>

#define OMI_ECHO_SIM_MAX_RIR  512    /* up to 32 ms tail @ 16 kHz */
#define OMI_ECHO_SIM_HIST      2048  /* ring of past reference samples (> delay + rir_len) */

/* 2nd-order IIR section (Direct Form I) — models the transducer frequency response. */
typedef struct { float b0, b1, b2, a1, a2, x1, x2, y1, y2; } omi_biquad;

typedef struct {
    int   delay;                     /* bulk delay in samples */
    int   rir_len;                   /* impulse-response length in samples */
    float gain;                      /* echo coupling (linear scale of the whole path) */
    float nl_ceiling;                /* soft-clip ceiling in sample units; 0 = linear (no NL) */
    int   color;                     /* apply the small-speaker coloring cascade */
    omi_biquad bq[3];                /* HPF + midrange peak + LPF: cheap speaker/mic band */
    float rir[OMI_ECHO_SIM_MAX_RIR];
    float hist[OMI_ECHO_SIM_HIST];
    int   hpos;
} omi_echo_sim;

/* Build an echo path. delay_samples = bulk latency; rir_len_samples = tail length;
 * coupling_db = echo level relative to the reference (e.g. -6 dB = weak, +3 dB = strong helmet
 * coupling); nl_ceiling = soft-clip ceiling in int16 units (0 = purely linear echo);
 * color != 0 applies the transducer band-shaping (bandlimit + midrange resonance) so the echo
 * sounds like a small cheap speaker in a shell rather than hi-fi. The RIR is deterministic
 * (fixed-seed decaying tail) so runs are repeatable. */
void omi_echo_sim_init(omi_echo_sim *s, int delay_samples, int rir_len_samples,
                       float coupling_db, float nl_ceiling, int color);

/* Produce `n` echo samples from `n` reference samples. echo[] may be added to a near-end frame
 * to form the simulated mic. ref and echo may not alias. */
void omi_echo_sim_process(omi_echo_sim *s, const int16_t *ref, int16_t *echo, int n);

#endif /* OMI_ECHO_SIM_H */
